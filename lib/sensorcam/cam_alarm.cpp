// CamAlarm: sensor reports, node health, what is saved before confirming, and the NVR delivery check.
#include "cam_alarm.h"
#include "cam_confirm_rules.h"
#include "cam_node_files.h"
#include "cam_number.h"
#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <new>
#include "cam_auth.h"
#include "cam_frames.h"
#include "cam_net.h"
#include "cam_soap.h"
#include "cam_text.h"
#include "cam_server_internal.h"

// The parts are the server's, with its defaults for any the board left out.
CamAlarm::CamAlarm(const CamConfig& cfg, CamChip& chip, CamRadio& radio, CamStore& store, CamStorage& storage, CamSensorTable& table,
                   const CamNodeImages& images, CamAlarmOutside& outside, CamMemoryFailures& failures, std::function<uint32_t()> millisFn)
    : cfg_(cfg),
      chip_(&chip),
      radio_(&radio),
      store_(&store),
      storage_(storage),
      table_(table),
      images_(images),
      outside_(outside),
      millis_(millisFn),
      failures_(failures),
      sensors_(CAM_MAX_SENSORS, cfg.holdMs),
      log_(storage),
      sealNumber_(cfg.sealStart),
      sealReserved_(cfg.sealStart + CAM_SEAL_BLOCK),
      sealKept_(cfg.sealStartKept),
      armMode_(cfg.armMode),
      disarmedUntil_(cfg.disarmedUntil),
      healthAlarm_(cfg.healthAlarm),
      rearmMinutes_(cfg.rearmMinutes) {}

void CamAlarm::begin() {
  notGot_.reserve(CAM_MAX_SENSORS);
  rescan();
  uint32_t used = 0, total = 0;
  if (chip_->storageUsage(used, total)) log_.setFileMax(camLogFileMax(total, HISTORY_ROOM));  // a smaller history on small storage
  log_.load();
  // The history's last word on the NVR still holds: if it was gone, only its return is logged next.
  for (int n = 0; n < log_.count(); n++) {
    uint8_t kind = log_.recent(n).kind;
    if (kind == CAM_EVENT_NVR_GONE || kind == CAM_EVENT_NVR_BACK) {
      nvrGone_ = kind == CAM_EVENT_NVR_GONE;
      break;
    }
  }
  loadWaiting();
  std::string alive;
  if (storage_.readFile(ALIVE_FILE, alive, 16) && alive.size() == 8) {  // seconds since 1970, little-endian
    uint64_t t = 0;
    for (int i = 7; i >= 0; i--) t = t << 8 | (uint8_t)alive[i];
    lastAlive_ = (time_t)(int64_t)t;
  }
  beganAt_ = nvrSeenAt_ = perimeterOffAt_ = interiorOffAt_ = millis_();
}

void CamAlarm::tick(uint32_t now) {
  rearmWhenDue(now);  // first, so an alert in this pass already counts
  logEarly(now);
  sensors_.tick(now);
  serviceDelayed(now);
  // Latched, so a long-dead sensor stays silent when the millisecond counter wraps.
  for (int i = 0; i < CAM_MAX_SENSORS; i++) {
    Health& h = table_.healthOf(i + 1);
    if (!table_.slotOf(i + 1).used || h.silent || now - (h.heard ? h.heardAt : h.watchedAt) <= table_.silentMsFor(i + 1)) continue;
    h.silent = true;
    healthAlert(i + 1, CAM_EVENT_SILENT, now);
  }
  for (int k = 1; k <= CAM_MAX_SENSORS; k++) {  // a node that stopped asking has given up, or restarted with what it had
    Node& n = table_.nodeAt(k);
    if (!n.updating || now - n.updateAt <= CAM_UPDATE_IDLE_MS) continue;
    n.updating = false;
    // Short of the end it gave up. With all of it, it restarted into it, and its info says how that went.
    const CamNodeImage* f = images_.forChip(n.info.chip);
    int id = table_.findNode(n.mac);
    if (f && n.updateEnd < n.updateSize && n.stoppedFor != f->number && id) {
      n.stoppedFor = f->number;
      nodeEvent(id, CAM_EVENT_NODE_UPDATE_STOPPED, true);
    }
  }
  // Reports since the last pass are saved together, then confirmed. If saves keep failing, they are confirmed unsaved after
  // CAM_CONFIRM_UNSAVED_MS, so nodes do not resend until their batteries die; only their replay after a restart is lost.
  if (confirmCount_) {
    bool kept = persist();
    if (kept)
      unsavedSince_ = 0;
    else if (!unsavedSince_)
      unsavedSince_ = now ? now : 1;  // never later than now, which would make the elapsed time wrap
    bool confirm = kept || now - unsavedSince_ >= confirmUnsavedMs_;
    for (int i = 0; confirm && radio_->hasEspNow() && i < confirmCount_; i++) {
      const Confirmation& c = confirmations_[i];
      if (c.usualMode)
        radio_->espNowSendUsual(c.mac, c.message, c.len);
      else
        radio_->espNowSend(c.mac, c.message, c.len);
    }
    confirmCount_ = 0;  // unconfirmed, the sensors resend, and each resend tries the save again
  }
  if (log_.waiting()) log_.save(outside_.downloadingHistory());
  if (waitingDirty_) saveWaiting();
  if (!startNoted_) noteHubStart(now);
  if (!heardRestored_ && chip_->wallTime() >= CAM_CLOCK_VALID_AFTER) restoreHeard(now);          // before the first write, which would forget it
  if (startNoted_ && (!aliveWritten_ || now - aliveAt_ >= CAM_ALIVE_EVERY_MS)) writeAlive(now);  // after the start is noted, which reads the old time
  if (cfg_.watchNvr) checkNvr(now);
  checkJamming(now);
}

int CamAlarm::webReport(const uint8_t mac[6], uint8_t input, const S2oReport& r) {
  int id = table_.findSlot(mac, input);
  // HTTP carries neither a paired node's key nor the hub's number: its alert counts, but does not show the node is there.
  bool present = id && !table_.nodeOf(id).paired;
  if (!applyReport(id, r, millis_(), present)) return 404;
  if (present && r.battery != S2O_BATTERY_UNKNOWN) noteBattery(id, r.battery);
  return persist() ? 200 : 507;
}

// Written straight into the event, without using the heap, so an alert is logged even when memory has run out.
void CamAlarm::logEvent(int id, const S2oReport& r, bool delayed, CamEventKind kind) {
  const Slot& s = table_.slotOf(id);
  char sensor[sizeof(CamEvent::sensor)];
  snprintf(sensor, sizeof(sensor), "%02X-%02X-%02X-%02X-%02X-%02X/%u", s.mac[0], s.mac[1], s.mac[2], s.mac[3], s.mac[4], s.mac[5], (unsigned)s.input);
  addEvent(sensor, s.name.c_str(), r, delayed, kind);
}

void CamAlarm::sensorNote(int id, CamEventKind kind) {
  if (id < 1 || id > board().count() || !table_.slotOf(id).used) return;
  S2oReport r;  // age 0: as it was said
  r.active = true;
  logEvent(id, r, false, kind);
}

// The hub's own events: in the history as sensor "hub", and sent as node problems.
bool CamAlarm::clearHistory(const std::string& from) {
  bool ok = log_.clear();
  hubEvent(CAM_EVENT_HISTORY_CLEARED, from, S2O_AGE_UNKNOWN, camEventMessage(CAM_EVENT_HISTORY_CLEARED, cfg_.hostName, from, S2O_AGE_UNKNOWN, false));
  return ok;
}

void CamAlarm::hubEvent(CamEventKind kind, const std::string& detail, uint32_t offS, const std::string& message, bool flag) {
  if (chip_->wallTime() < CAM_CLOCK_VALID_AFTER && millis_() - beganAt_ < CAM_START_CLOCK_WAIT_MS && early_.size() < CAM_EARLY_EVENTS) {
    early_.push_back(EarlyEvent{detail, flag, kind, offS, millis_()});
  } else {
    S2oReport r;  // age 0: it happened when it was logged
    r.active = flag;
    addEvent("hub", detail.c_str(), r, false, kind, offS);
  }
  outside_.notifyHubHook(kind, detail, message);
}

// Events from before the clock was set, back-dated once it is, or undated if it never comes.
void CamAlarm::logEarly(uint32_t now) {
  if (early_.empty()) return;
  time_t t = chip_->wallTime();
  bool clockOk = t >= CAM_CLOCK_VALID_AFTER;
  if (!clockOk && now - beganAt_ < CAM_START_CLOCK_WAIT_MS) return;
  for (const EarlyEvent& e : early_) {
    S2oReport r;
    r.active = e.flag;
    addEvent("hub", e.detail.c_str(), r, false, e.kind, e.offS, clockOk ? t - (time_t)((now - e.at) / 1000) : 0);
  }
  std::vector<EarlyEvent>().swap(early_);
}

void CamAlarm::addEvent(const char* sensor, const char* text, const S2oReport& r, bool delayed, CamEventKind kind, uint32_t offS, time_t received) {
  CamEvent e;
  e.received = received ? received : chip_->wallTime();
  e.age = r.age;
  snprintf(e.sensor, sizeof(e.sensor), "%s", sensor);
  camCopyText(e.text, sizeof(e.text), text);
  e.offS = offS;
  e.kind = kind;
  e.active = r.active;
  e.delayed = delayed;
  e.battery = r.battery;
  e.targetCount = r.targetCount;
  for (int i = 0; i < S2O_MAX_TARGETS; i++) e.targets[i] = r.targets[i];
  if (kind == CAM_EVENT_TEST_ALERT && e.received > lastTestAt_) lastTestAt_ = e.received;
  log_.add(e);
}

// Before a planned restart, so an alert checked since the last save does not replay after it.
void CamAlarm::saveNow() {
  log_.save(outside_.downloadingHistory());
  saveWaiting();
  writeAlive(millis_());  // a planned restart then knows exactly when the hub stopped
}

// Called before reports are confirmed, so a confirmed alert survives a power cut. True when everything is on storage.
bool CamAlarm::persist() {
  bool events = log_.save(outside_.downloadingHistory());  // a failed save is tried again, since confirmations wait on it
  if (waitingDirty_ || pendingChanged_ || waitingSaveFailed_) saveWaiting();
  return events && !waitingSaveFailed_;
}

// Alerts still owed an NVR record (waiting past events, then unchecked alerts), replayed as past events after a restart.
// waiting.bin: "WAIT", version 1, the count, then 9 bytes each: MAC, input, direction, flags (1 several sensors, 2 missed
// by the NVR and waiting for it to listen, 4 already logged as missed).
void CamAlarm::saveWaiting() {
  std::string out = "WAIT";
  auto add = [&](const uint8_t mac[6], uint8_t input, uint8_t direction, bool several, bool missed, bool replay) {
    out.append((const char*)mac, 6);
    out += (char)input;
    out += (char)direction;
    out += (char)((several ? 1 : 0) | (missed ? 2 : 0) | (replay ? 4 : 0));
  };
  out += (char)1;
  out += (char)0;  // the count, filled in below
  for (int n = 0; n < delayed_.count(); n++)
    add(delayed_.at(n).mac, delayed_.at(n).input, delayed_.at(n).direction, delayed_.at(n).several, false, delayed_.at(n).replay);
  const CamDelayedQueue& missed = delivery_.missed();
  for (int n = 0; n < missed.count(); n++) add(missed.at(n).mac, missed.at(n).input, 0, missed.at(n).several, true, true);
  for (int id = 1; id <= sensors_.count(); id++) {
    const CamPendingCheck& p = delivery_.pending(id);
    if (table_.slotOf(id).used && p.on) add(p.mac, p.input, 0, p.several, false, p.replay);
  }
  out[5] = (char)((out.size() - 6) / 9);
  waitingSaveFailed_ = !storage_.writeFile(WAITING_FILE, out.data(), out.size());
  waitingDirty_ = pendingChanged_ = false;
}

void CamAlarm::loadWaiting() {
  std::string in;
  if (!storage_.readFile(WAITING_FILE, in, 6 + 255 * 9) || in.size() < 6 || in.compare(0, 4, "WAIT") != 0 || in[4] != 1) return;
  size_t count = (uint8_t)in[5];
  if (in.size() != 6 + count * 9) return;
  uint32_t now = millis_();
  for (size_t i = 0; i < count; i++) {
    const uint8_t* p = (const uint8_t*)in.data() + 6 + i * 9;
    int id = table_.findSlot(p, p[6]);
    if (!id) continue;  // deleted since
    if (p[8] & 2)
      delivery_.keepMissed(p, p[6], p[8] & 1, holdFor(id), now);
    else
      delayed_.add(p, p[6], p[7], false, now, holdFor(id), p[8] & 1, (p[8] & 4) != 0);  // old times mean nothing on a new millis() clock
  }
  waitingDirty_ = count > 0;
}

// Rewritten every 10 minutes while the clock is set, so after a power cut the hub can say how long it was off.
void CamAlarm::writeAlive(uint32_t now) {
  aliveAt_ = now;
  aliveWritten_ = true;
  uint64_t t = (uint64_t)(int64_t)chip_->wallTime();
  char out[8];  // seconds since 1970, little-endian
  for (int i = 0; i < 8; i++) out[i] = (char)(t >> (8 * i));
  if ((int64_t)t < (int64_t)CAM_CLOCK_VALID_AFTER) return;
  storage_.writeFile(ALIVE_FILE, out, sizeof(out));
  if (!heardRestored_) return;  // what the last run knew is not read yet: written now, it would be lost
  try {
    std::string heard;
    for (int id = 1; id <= CAM_MAX_SENSORS; id++) {
      const Health& h = table_.healthOf(id);
      if (!table_.slotOf(id).used || !h.heard) continue;
      heard +=
          table_.slotName(id) + " " + std::to_string((long long)((int64_t)t - (int64_t)((now - h.heardAt) / 1000))) + (h.silent ? " 1\n" : " 0\n");
    }
    storage_.writeFile(HEARD_FILE, heard.data(), heard.size());
  } catch (const std::bad_alloc&) {
    failures_.note();
  }
}

// Each sensor's last report and whether it was told silent, so silence counts across restarts. Less the time between
// writes, so none is told silent early; a sensor heard since the start keeps what it has.
void CamAlarm::restoreHeard(uint32_t now) {
  heardRestored_ = true;
  std::string text;
  if (!storage_.readFile(HEARD_FILE, text, 8192)) return;
  int64_t wall = (int64_t)chip_->wallTime();
  std::string line;
  for (size_t at = 0; camNextLine(text, at, line);) {
    // "AA-BB-CC-DD-EE-01/1 1794000000 0": the sensor, its last report and whether it was told silent.
    size_t a = line.find(' '), b = a == std::string::npos ? a : line.find(' ', a + 1);
    if (b == std::string::npos || b + 2 != line.size() || (line[b + 1] != '0' && line[b + 1] != '1')) continue;
    std::string name = line.substr(0, a);
    long long t = 0;
    if (!camNumber(line.data() + a + 1, line.data() + b, t)) continue;
    bool told = line[b + 1] == '1';
    int id = table_.slotForPath(name);
    if (!id || table_.healthOf(id).heard) continue;
    int64_t ago = wall - t - (int64_t)(CAM_ALIVE_EVERY_MS / 1000);
    ago = ago < 0 ? 0 : ago > 40LL * 86400 ? 40LL * 86400 : ago;  // within the millisecond count's reach
    Health& h = table_.healthOf(id);
    h.heard = true;
    h.heardAt = now - (uint32_t)(ago * 1000);
    h.silent = told;
  }
}

// Off its network, nothing reaches the NVR, and someone may be keeping it off.
void CamAlarm::networkLost(uint32_t seconds) {
  hubEvent(CAM_EVENT_NETWORK_LOST, "", seconds, camEventMessage(CAM_EVENT_NETWORK_LOST, cfg_.hostName, "", seconds, false));
}

// The main network is where the NVR is meant to be: off it, alerts may not reach it, so each move is told at once.
void CamAlarm::backupNetwork(bool on, const std::string& name) {
  hubEvent(CAM_EVENT_BACKUP_NETWORK, name, S2O_AGE_UNKNOWN, camEventMessage(CAM_EVENT_BACKUP_NETWORK, cfg_.hostName, name, S2O_AGE_UNKNOWN, !on), on);
}

// Told at once: the saved networks changed, which nobody did by hand.
void CamAlarm::networksSwapped(const std::string& main) {
  hubEvent(CAM_EVENT_NETWORKS_SWAPPED, main, S2O_AGE_UNKNOWN,
           camEventMessage(CAM_EVENT_NETWORKS_SWAPPED, cfg_.hostName, main, S2O_AGE_UNKNOWN, false));
}

// A faked time could move quiet hours over an alert, so a reading refused for it is the hub's problem to report.
void CamAlarm::timeRefused(int64_t stepS) {
  std::string detail = (stepS > 0 ? "+" : "") + std::to_string((long long)stepS) + " s";
  hubEvent(CAM_EVENT_TIME_REFUSED, detail, S2O_AGE_UNKNOWN, camEventMessage(CAM_EVENT_TIME_REFUSED, cfg_.hostName, detail, S2O_AGE_UNKNOWN, false));
}

int CamAlarm::clearWaiting() {
  if (sensors_.anyActive()) return -1;
  int n = 0;
  CamDelayed gone;
  while (delayed_.take(gone)) n++;
  while (delivery_.takeMissed(gone)) n++;
  delivery_.forgetChecks();  // whether alerts already sent reached the NVR: not counted, as none is an alert waiting
  waitingDirty_ = true;      // saved on the next pass, so a restart does not bring them back
  std::string detail = std::to_string(n);
  hubEvent(CAM_EVENT_WAITING_CLEARED, detail, S2O_AGE_UNKNOWN,
           camEventMessage(CAM_EVENT_WAITING_CLEARED, cfg_.hostName, detail, S2O_AGE_UNKNOWN, false));
  return n;
}

// Logged once the network is up, and once the clock is set or has had long enough to be.
void CamAlarm::noteHubStart(uint32_t now) {
  time_t t = chip_->wallTime();
  bool clockOk = t >= CAM_CLOCK_VALID_AFTER;
  if (startNoted_ || !networkSeen_ || (!clockOk && now - beganAt_ < CAM_START_CLOCK_WAIT_MS)) return;
  startNoted_ = true;
  bool offKnown = clockOk && lastAlive_ >= CAM_CLOCK_VALID_AFTER && t >= lastAlive_ && (int64_t)(t - lastAlive_) < (int64_t)S2O_AGE_UNKNOWN;
  uint32_t off = offKnown ? (uint32_t)(t - lastAlive_) : S2O_AGE_UNKNOWN;
  // The detail (English, translated where shown): why, and the new firmware if it changed. The message adds the firmware
  // before and any notifications the restart lost.
  std::string reason = cfg_.startReason.empty() ? std::string("unknown") : cfg_.startReason;
  if (cfg_.firmwareChanged && !cfg_.firmwareVersion.empty()) reason = camStartDetail(reason, camVersionShort(cfg_.firmwareVersion));
  std::string message = camEventMessage(CAM_EVENT_HUB_STARTED, cfg_.hostName, reason, off, false);
  if (cfg_.firmwareChanged && !cfg_.firmwareBefore.empty()) message += "\n" + camText("It ran {0} before.", {camVersionSaid(cfg_.firmwareBefore)});
  if (cfg_.notificationsLost)
    message += "\n⚠️ " + camText("{0} notifications waiting to be sent were lost with the restart.", {std::to_string(cfg_.notificationsLost)});
  hubEvent(CAM_EVENT_HUB_STARTED, reason, off, message, !cfg_.startPlanned);
  // A crash loop otherwise shows only as brief gaps. Counted from the history, so it needs the clock.
  if (cfg_.startPlanned || !clockOk) return;
  int starts = 0;
  for (int n = 0; n < log_.count(); n++) {
    const CamEvent& e = log_.recent(n);
    starts += e.kind == CAM_EVENT_HUB_STARTED && e.active && e.received >= t - 3600;
  }
  if (starts < RESTART_LOOP_STARTS) return;
  std::string detail = std::to_string(starts) + " times in an hour";
  hubEvent(CAM_EVENT_RESTART_LOOP, detail, S2O_AGE_UNKNOWN, camEventMessage(CAM_EVENT_RESTART_LOOP, cfg_.hostName, detail, S2O_AGE_UNKNOWN, false));
}

#ifdef CAM_TEST_HOOKS
void CamAlarm::setNvrGoneMs(uint32_t ms) {
  nvrGoneMs_ = ms;
  nvrSeenAt_ = millis_();
  nvrGone_ = false;
}
#endif

// Saved with the report that started the alert, so an alert costs one write. One cleared since may replay after a power
// cut: a false alert rather than a missed one.
void CamAlarm::startAlert(int id, bool delayed, uint32_t now, bool replay) {
  if (!cfg_.watchNvr) return;  // nothing would check it
  delivery_.started(id, table_.slotOf(id).mac, table_.slotOf(id).input, delayed, sensors_.several(id), replay, holdFor(id), now);
  pendingChanged_ = true;
}

// See CamDeliveryWatch. One the NVR did not get is logged and sent, because nothing else would show it is missing.
void CamAlarm::checkNvr(uint32_t now) {
  bool listening = outside_.nvrListening(now);
  CamDelayed missed;
  while (listening && delivery_.takeMissed(missed)) {  // what the NVR missed plays now, as past events
    int id = table_.findSlot(missed.mac, missed.input);
    if (id) delayed_.add(missed.mac, missed.input, missed.direction, false, now, holdFor(id), missed.several, true);
    waitingDirty_ = true;
  }
  if (listening) {
    nvrSeenAt_ = now;
    if (nvrGone_) hubEvent(CAM_EVENT_NVR_BACK, "", S2O_AGE_UNKNOWN, camEventMessage(CAM_EVENT_NVR_BACK, cfg_.hostName, "", S2O_AGE_UNKNOWN, false));
    nvrGone_ = false;
  } else if (!nvrGone_ && now - nvrSeenAt_ >= nvrGoneMs_) {
    hubEvent(CAM_EVENT_NVR_GONE, "", S2O_AGE_UNKNOWN, camEventMessage(CAM_EVENT_NVR_GONE, cfg_.hostName, "", S2O_AGE_UNKNOWN, false));
    nvrGone_ = true;  // after, so one that ran out of memory is tried again
  }
  notGot_.clear();
  delivery_.check(now, [&](uint32_t at) { return outside_.nvrToldSince(at); }, notGot_);
  for (const CamDeliveryWatch::Missed& m : notGot_) {
    waitingDirty_ = true;
    if (!m.log || !table_.slotOf(m.id).used) continue;  // a replay that failed again waits again, without a second entry
    S2oReport r;
    r.battery = table_.healthOf(m.id).battery;
    r.active = true;
    logEvent(m.id, r, m.delayed, CAM_EVENT_NOT_DELIVERED);
    outside_.notifyHook(m.id, CAM_EVENT_NOT_DELIVERED, m.delayed);
  }
}

void CamAlarm::healthAlert(int id, CamEventKind kind, uint32_t now) {
  S2oReport r;
  r.battery = table_.healthOf(id).battery;
  logEvent(id, r, false, kind);
  outside_.notifyHook(id, kind, false);
  if (!healthAlarm_) return;
  interruptPastEvent(now);
  sensors_.trigger(id, now, 0, false, holdFor(id));
}

uint32_t CamAlarm::holdFor(int id) const {
  uint32_t seconds = table_.slotOf(id).settings.holdS;
  return seconds ? seconds * 1000 : cfg_.holdMs;
}

bool CamAlarm::quietNow(int id) const { return camQuiet(table_.slotOf(id).settings, chip_->localMinute()); }

// present: the report proves the node is there now. One possibly played back still raises its alert, but says nothing
// of the node being there or of its battery.
bool CamAlarm::applyReport(int id, const S2oReport& r, uint32_t now, bool present) {
  if (id < 1 || id > sensors_.count()) return false;
  Health& h = table_.healthOf(id);
  if (present) {
    h.heard = true;
    h.heardAt = now;
    if (h.silent) {  // logged, so the Timeline can tell when a sensor could not have seen anything
      h.silent = false;
      S2oReport back;
      back.battery = r.battery;
      logEvent(id, back, false, CAM_EVENT_HEARD_AGAIN);
    }
  }
  // A sensor firing on the node's built-in hardware shows that is what is wired: the hub stops asking for it. Not the
  // tamper switch, input 2, which says nothing of the sensor.
  CamSensorTable::Node& node = table_.nodeOf(id);
  if (present && r.active && table_.slotOf(id).input != 2 && node.info.hasHardware && node.info.hardware.number == 0 && !node.settings.hwSet &&
      !node.settings.hwOk) {
    node.settings.hwOk = true;
    camWriteNodeFile(storage_, camMacText(table_.slotOf(id).mac), CamNodeFile{node.settings, node.info});
  }
  bool batteryWentLow = false;
  if (present && r.battery != S2O_BATTERY_UNKNOWN) {  // a report without a reading must not erase the last one
    h.battery = r.battery;
    if (r.battery <= LOW_BATTERY_PERCENT && !h.lowBattery) {
      h.lowBattery = true;
      batteryWentLow = true;
    } else if (r.battery >= LOW_BATTERY_PERCENT + 5) {  // the gap stops a reading near the limit from alerting again and again
      h.lowBattery = false;
    }
  }

  uint32_t lateAfter = table_.nodeOf(id).settings.lateS ? table_.nodeOf(id).settings.lateS : CAM_PAST_AFTER_S;
  bool late = r.age > lateAfter;  // an unknown age counts as late
  bool wasActive = sensors_.active(id);
  bool wasReported = h.reported;
  h.reported = r.active;
  bool quiet = r.active && quietNow(id);                                               // logged, but the NVR is not told
  CamEventKind heldKind = r.active && !quiet ? heldAs(id, r, now) : CAM_EVENT_REPORT;  // the same, for the arm mode
  bool disarmed = heldKind != CAM_EVENT_REPORT;
  bool held = quiet || disarmed;
  if (r.active && late && !held) {
    queueDelayed(id, r, now);
  } else if (r.active && !held) {
    interruptPastEvent(now);
    // Starts the alert, or extends it, so activations closer together than the hold make one NVR record.
    sensors_.trigger(id, now, reportDirection(r), false, holdFor(id));
    if (!wasActive) startAlert(id, false, now);
  }
  // A clear report does not end the alert early: it ends when its hold runs out. An activation is logged unless it
  // repeats one whose alert is still running; unchanged repeats and heartbeats would push real events out of the log.
  if (late || (r.active ? !wasReported || !wasActive : wasReported))
    logEvent(id, r, late, quiet ? CAM_EVENT_QUIET_ALERT : disarmed ? heldKind : CAM_EVENT_REPORT);
  if (r.active && !held && (late || !wasActive)) outside_.notifyHook(id, CAM_EVENT_REPORT, late);
  if (batteryWentLow) healthAlert(id, CAM_EVENT_LOW_BATTERY, now);
  // Each activation, as logged above, counts; held ones too, since the sensor fired all the same.
  if (r.active && (late || !wasReported || !wasActive) && h.busy.note(now, busyAlerts_)) {
    logEvent(id, r, false, CAM_EVENT_BUSY_SENSOR);
    outside_.notifyHook(id, CAM_EVENT_BUSY_SENSOR, false);
  }
  return true;
}

// A live alert must not share an NVR record with a past event: the past event stops and goes back in the queue.
void CamAlarm::interruptPastEvent(uint32_t now) {
  int id = playingId_;
  playingId_ = 0;
  if (!id || !sensors_.pastEvent(id)) return;
  sensors_.clear(id);
  delivery_.forget(id);  // it never finished, so it is not checked; it plays again instead
  delayed_.add(playing_.mac, playing_.input, playing_.direction, false, now, holdFor(id), playing_.several, playing_.replay);
  waitingDirty_ = true;
}

// A late alert waits for its own NVR record; CamDelayedQueue decides which alerts share one.
void CamAlarm::queueDelayed(int id, const S2oReport& r, uint32_t now) {
  const Slot& s = table_.slotOf(id);
  bool known = r.age != S2O_AGE_UNKNOWN && r.age < 1000000;  // the millisecond clock covers 49 days
  delayed_.add(s.mac, s.input, reportDirection(r), known, known ? now - r.age * 1000 : now, holdFor(id));
  waitingDirty_ = true;
}

#ifdef CAM_TEST_HOOKS
void CamAlarm::endAlerts() {
  for (int id = 1; id <= sensors_.count(); id++) sensors_.clear(id);
}

void CamAlarm::forgetWaiting() {
  CamDelayed gone;
  while (delayed_.take(gone)) {
  }
  waitingDirty_ = true;
}
#endif

void CamAlarm::espNowReport(const uint8_t mac[6], const uint8_t* data, int len, int8_t rssi, bool sealed) {
  if (!sealed && len >= 1 && data[0] == S2O_SEALED_AEAD) {
    sealedPacket(mac, data, len, rssi);
    return;
  }
  if (len >= 1 && data[0] == S2O_INFO) {
    nodeInfoPacket(mac, data, len, sealed);
    return;
  }
  S2oReport r;
  if (!(sealed ? s2oReadReport(data, len, r) : parseSensorPacket(data, len, r))) return;
  // A paired node signs with its own key, and only that key is accepted from it; the others share the ESP-NOW key.
  int id = table_.findSlot(mac, r.input);
  Node* node = id ? &table_.nodeOf(id) : nullptr;
  const std::string& key = table_.keyFor(node);
  CamPacketCheck check = camCheckPacket(mac, data, len, key, r, sealed);
  if (check == CAM_PACKET_INVALID) return;
  if (id == 0) {  // listed only when correctly signed, so made-up senders cannot push a real new node off the page
    if (check == CAM_PACKET_SIGNED) table_.noteUnknown(mac, r.input, rssi, millis_());
    return;
  }
  Health& h = table_.healthOf(id);
  // Never refused for its report number: a sensor that restarts its count must not lose an alert.
  if (check == CAM_PACKET_BAD_SIGNATURE) return refuseSignature(id);
  noteSignal(id, rssi);
  node->sealed = sealed;
  // A paired node echoes the number from the hub's last confirmation, so a report played back cannot keep a stolen node
  // looking alive; one that does not is asked to prove it is there. Nodes on the shared key have no such number.
  bool present = !node->paired || (r.fresh && (r.fresh == node->fresh || r.fresh == node->freshBefore));
  // A resend is ignored, only within a short window, so a restarted sensor reusing the last number is still heard.
  uint32_t now = millis_();
  bool resend = h.counterSeen && h.counter == r.counter && h.counterActive == r.active && now - h.counterAt < CAM_RESEND_WINDOW_MS;
  // A report with the number sent with the blink request shows the node blinked.
  if (node->findAsked && node->findSent && r.fresh && r.fresh == node->findFresh) {
    node->findAsked = false;
    node->found = true;
    node->foundAt = now;
  }
  if (!resend && r.active && present) {  // the info that follows says how long it took
    node->alertTimeDue = true;
    node->alertAt = now;
  }
  // The test alert the node was asked for carries that ask's number, and is handled as the hub's own test alert.
  bool test = node->testSent && r.active && r.fresh && r.fresh == node->testFresh;
  if (resend && h.resends < 255) h.resends++;
  if (!resend) {
    h.counterSeen = true;
    h.counter = r.counter;
    h.counterAt = now;
    h.counterActive = r.active;
    h.resends = 0;
    if (test) {
      node->testAsked = node->testSent = false;
      node->tested = true;
      node->testAt = now;
      testAlert(id);
    } else {
      applyReport(id, r, now, present);
    }
    if (node->paired) {  // a new number for the next report; the one before stays good, for a confirmation that was lost
      node->freshBefore = node->fresh;
      node->fresh = freshNumber();
    }
  }
  // Confirmed once saved (tick() saves the batch, then sends), so a power cut cannot lose an alert the node stopped
  // resending; a resend is confirmed again. A sealed report is confirmed sealed.
  if (confirmCount_ < MAX_CONFIRMATIONS) {
    Confirmation& slot = confirmations_[confirmCount_++];
    memcpy(slot.mac, mac, 6);
    S2oForNode extra = forNode(id);
    CamConfirmFacts facts;
    facts.paired = node->paired;
    facts.present = present;
    facts.resend = resend;
    facts.resends = h.resends;
    facts.active = r.active;
    facts.inLongRange = node->info.longRange;
    slot.usualMode = camConfirmRules(facts, extra).usualMode;  // cam_confirm_rules.h says why
    if (extra.testAlert) {
      node->testSent = true;
      node->testFresh = extra.fresh;
    }
    if (extra.find) {  // a node on the shared key has no number to show it got it: asked once
      node->findSent = true;
      node->findFresh = extra.fresh;
      if (!node->paired) {
        node->findAsked = false;
        node->found = true;
        node->foundAt = now;
      }
    }
    // Without a reserved number it goes signed: that shows the report, but a reused number would show far more.
    uint32_t number = 0;
    if (sealed && takeSeal(number)) {
      uint8_t body[S2O_CONFIRMATION_BODY_MAX];
      int bodyLen = s2oConfirmationBody(r, extra, body);
      slot.len = (uint8_t)camSeal(mac, number, body, bodyLen, key, true, slot.message);
    } else {
      slot.len = (uint8_t)camConfirmationInto(mac, r, extra, key, slot.message);
    }
  }
  // After the confirmation is queued, as this may need memory, and an alert must not wait on it.
  if (!resend && present && r.battery != S2O_BATTERY_UNKNOWN) noteBattery(id, r.battery);
  if (present && rssi != 0) noteSignalHour(id, rssi);
}

// Only a node the hub knows can be opened, with its key; inside is a report or node info, handled as if sent plain.
void CamAlarm::sealedPacket(const uint8_t mac[6], const uint8_t* data, int len, int8_t rssi) {
  int id = table_.findNode(mac);
  if (!id) return;
  uint8_t inner[S2O_SEALED_MAX_INNER];
  int n = camOpenSealed(mac, data, len, table_.keyFor(&table_.nodeOf(id)), false, inner, sizeof(inner));
  if (n < 0) return refuseSignature(id);
  if (n == 0 || (inner[0] != S2O_REPORT && inner[0] != S2O_INFO)) return;
  espNowReport(mac, inner, n, rssi, true);
}

// A node's own event, logged on its first sensor with the battery it last said, and sent if send.
void CamAlarm::nodeEvent(int id, CamEventKind kind, bool send) {
  S2oReport r;
  r.battery = table_.healthOf(id).battery;
  logEvent(id, r, false, kind);
  if (send) outside_.notifyHook(id, kind, false);
}

// See CamJamWatch. Only nodes with a report interval, heard since the start and not already silent.
void CamAlarm::checkJamming(uint32_t now) {
  const int count = CAM_MAX_SENSORS;
  bool heard[CAM_MAX_SENSORS] = {false}, silent[CAM_MAX_SENSORS], overdue[CAM_MAX_SENSORS] = {false};
  uint32_t last[CAM_MAX_SENSORS] = {0};
  int first[CAM_MAX_SENSORS] = {0};  // the node's first sensor, for an NVR alarm
  for (bool& s : silent) s = true;
  for (int id = 1; id <= CAM_MAX_SENSORS; id++) {
    const Slot& s = table_.slotOf(id);
    int n = s.node - 1;
    if (!s.used || n < 0 || n >= count) continue;
    const Health& h = table_.healthOf(id);
    if (!first[n]) first[n] = id;
    silent[n] = silent[n] && h.silent;
    if (h.heard && (!heard[n] || (int32_t)(h.heardAt - last[n]) > 0)) last[n] = h.heardAt;
    heard[n] = heard[n] || h.heard;
  }
  for (int n = 0; n < count; n++) {
    const Node& node = table_.nodeAt(n + 1);
    uint32_t every = node.info.everyS ? node.info.everyS : node.settings.everyS;
    uint32_t late = overdueMs_ ? overdueMs_ : camOverdueMs(every);
    overdue[n] = node.used && every && first[n] && heard[n] && !silent[n] && now - last[n] > late;
  }
  int together = jam_.update(overdue, count, now);
  if (!together) return;
  std::string detail = std::to_string(together) + " nodes";
  hubEvent(CAM_EVENT_JAMMING, detail, S2O_AGE_UNKNOWN, camEventMessage(CAM_EVENT_JAMMING, cfg_.hostName, detail, S2O_AGE_UNKNOWN, false));
  if (!healthAlarm_) return;  // as for a silent node: the NVR records it as an alert from each of them
  interruptPastEvent(now);
  for (int n = 0; n < count; n++)
    if (jam_.together(n) && first[n]) sensors_.trigger(first[n], now, 0, false, holdFor(first[n]));
}

// Smoothed, so a single weak packet does not count. Weak after a few, and strong again only with some margin.
void CamAlarm::noteSignal(int id, int8_t rssi) {
  Health& h = table_.healthOf(id);
  h.rssi = rssi;
  if (rssi == 0) return;  // not measured
  h.rssiAvg8 = h.rssiCount ? (int16_t)(h.rssiAvg8 + (rssi * 8 - h.rssiAvg8) / 4) : (int16_t)(rssi * 8);
  if (h.rssiCount < 255) h.rssiCount++;
  if (!h.weak && h.rssiCount >= 3 && h.rssiAvg8 < WEAK_SIGNAL_DBM * 8) {
    h.weak = true;
    S2oReport r;
    r.battery = h.battery;
    logEvent(id, r, false, CAM_EVENT_WEAK_SIGNAL);
    outside_.notifyHook(id, CAM_EVENT_WEAK_SIGNAL, false);
  } else if (h.weak && h.rssiAvg8 > (WEAK_SIGNAL_DBM + 5) * 8) {
    h.weak = false;
  }
}

// Late alerts play back one at a time so each becomes its own NVR record.
void CamAlarm::serviceDelayed(uint32_t now) {
  // The flag keeps the comparison valid: an old timestamp alone would look like the future after 24.8 days.
  if (delayedGap_ && (int32_t)(now - nextDelayedAt_) >= 0) delayedGap_ = false;
  CamDelayed d;
  // Not while the NVR is not listening, as after a power cut: it would only be logged as missed and wait again.
  if (cfg_.watchNvr && !outside_.nvrListening(now)) return;
  if (sensors_.anyActive() || delayedGap_ || !delayed_.take(d)) return;
  waitingDirty_ = true;
  int id = table_.findSlot(d.mac, d.input);
  if (id) {  // it may have been deleted while waiting
    sensors_.trigger(id, now, d.direction, true, holdFor(id), d.several);
    playingId_ = id;
    playing_ = d;
    startAlert(id, true, now, d.replay);
  }
  nextDelayedAt_ = now + (id ? holdFor(id) : cfg_.holdMs) + CAM_PAST_GAP_MS;
  delayedGap_ = true;
}

// The table reads the folders; the alarm lets go of what was the gone sensors', and tells the others.
void CamAlarm::rescan() {
  CamSensorTable::Changes c = table_.rescan(millis_());
  if (!c.readable) return;  // a folder that cannot be read changes nothing
  for (int i = 0; i < CAM_MAX_SENSORS; i++) {
    if (c.gone[i]) {  // its alert and its delivery check go with it
      sensors_.clear(i + 1);
      delivery_.forget(i + 1);
    }
    if (c.fresh[i]) outside_.sensorReset(i + 1);
  }
  outside_.sensorsRescanned(c.listChanged);  // a sensor or a name changed, so Home Assistant is told again
  // Long Range: the radio hears it while any node is set to use it, and answers in it each node that says it sends it.
  for (int n = 1; n <= CAM_MAX_SENSORS; n++) {
    const Node& node = table_.nodeAt(n);
    if (!node.used) continue;
    if (node.settings.longRange) radio_->allowLongRange();
    radio_->espNowLongRange(node.mac, node.info.longRange);
  }
}

// A sealed-message number, used only once its block is saved as reserved: reused under a node's key, it would expose
// both messages and allow forgeries. False when the block cannot be saved; the caller signs instead.
bool CamAlarm::takeSeal(uint32_t& number) {
  if (!sealKept_ || sealNumber_ == sealReserved_) {
    if (!store_->sealReserve(sealNumber_ + CAM_SEAL_BLOCK)) {
      sealKept_ = false;
      return false;
    }
    sealReserved_ = sealNumber_ + CAM_SEAL_BLOCK;
    sealKept_ = true;
  }
  number = sealNumber_++;
  return true;
}
