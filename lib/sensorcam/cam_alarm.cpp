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
  // The NVR not listening when the hub stopped, as the history's last word on it says, is so still until it listens:
  // so that is logged, as it would have been had the hub not restarted, and not its going again.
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
  // Reports that arrived since the last pass are saved together, and only then confirmed. Saves that keep failing, as on
  // storage that failed, would have every node resend each report until its battery ran out, though each alert went to
  // the NVR when it came: after CAM_CONFIRM_UNSAVED_MS of them, reports are confirmed unsaved, which loses only their
  // replay after a restart of the hub.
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
  if (log_.waiting()) log_.save(outside_.downloadingHistory());  // events from anything else: an addition to the log is cheap
  if (waitingDirty_) saveWaiting();                              // small, and it is what a restart would replay
  if (!startNoted_) noteHubStart(now);
  if (startNoted_ && (!aliveWritten_ || now - aliveAt_ >= CAM_ALIVE_EVERY_MS)) writeAlive(now);  // after the start is noted, which reads the old time
  if (cfg_.watchNvr) checkNvr(now);
  checkJamming(now);
}

int CamAlarm::webReport(const uint8_t mac[6], uint8_t input, const SensorReport& r) {
  int id = table_.findSlot(mac, input);
  // A paired node proves it is there with its own key and the hub's number, and HTTP carries neither: its alert counts,
  // but not as the node being there, or anyone with the shared token could keep a stolen node looking alive.
  bool present = id && !table_.nodeOf(id).paired;
  if (!applyReport(id, r, millis_(), present)) return 404;
  if (present && r.battery != CAM_BATTERY_UNKNOWN) noteBattery(id, r.battery);
  return persist() ? 200 : 507;
}

// Written straight into the event, without using the heap, so an alert is logged even when memory has run out.
void CamAlarm::logEvent(int id, const SensorReport& r, bool delayed, CamEventKind kind) {
  const Slot& s = table_.slotOf(id);
  char sensor[sizeof(CamEvent::sensor)];
  snprintf(sensor, sizeof(sensor), "%02X-%02X-%02X-%02X-%02X-%02X/%u", s.mac[0], s.mac[1], s.mac[2], s.mac[3], s.mac[4], s.mac[5], (unsigned)s.input);
  addEvent(sensor, s.name.c_str(), r, delayed, kind);
}

// The hub's own events: in the history as sensor "hub", and sent as node problems.
void CamAlarm::hubEvent(CamEventKind kind, const std::string& detail, uint32_t offS, const std::string& message, bool flag) {
  if (chip_->wallTime() < CAM_CLOCK_VALID_AFTER && millis_() - beganAt_ < CAM_START_CLOCK_WAIT_MS && early_.size() < CAM_EARLY_EVENTS) {
    early_.push_back(EarlyEvent{detail, flag, kind, offS, millis_()});
  } else {
    SensorReport r;  // age 0: it happened when it was logged
    r.active = flag;
    addEvent("hub", detail.c_str(), r, false, kind, offS);
  }
  outside_.notifyHubHook(kind, detail, message);
}

// Once the clock is set, each at the time it happened, by how long ago that was; or, should the clock not come, as
// "hub started" waits for it, without one.
void CamAlarm::logEarly(uint32_t now) {
  if (early_.empty()) return;
  time_t t = chip_->wallTime();
  bool clockOk = t >= CAM_CLOCK_VALID_AFTER;
  if (!clockOk && now - beganAt_ < CAM_START_CLOCK_WAIT_MS) return;
  for (const EarlyEvent& e : early_) {
    SensorReport r;
    r.active = e.flag;
    addEvent("hub", e.detail.c_str(), r, false, e.kind, e.offS, clockOk ? t - (time_t)((now - e.at) / 1000) : 0);
  }
  std::vector<EarlyEvent>().swap(early_);
}

void CamAlarm::addEvent(const char* sensor, const char* text, const SensorReport& r, bool delayed, CamEventKind kind, uint32_t offS,
                        time_t received) {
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
  for (int i = 0; i < CAM_MAX_TARGETS; i++) e.targets[i] = r.targets[i];
  if (kind == CAM_EVENT_TEST_ALERT && e.received > lastTestAt_) lastTestAt_ = e.received;
  log_.add(e);
}

// Before a planned restart. The alerts waiting for an NVR record are written as they are: one whose delivery has been
// checked since it was saved would otherwise play again after the restart, as a past event.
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

// Alerts that still need an NVR record: the past events waiting their turn, then the alerts whose recording has not yet
// been checked. After a restart they all play back as past events, because the NVR may never have got them.
// waiting.bin: "WAIT", version 1, the count, then 9 bytes each: MAC address, input, direction, and flags: 1 if it stands
// for several sensors, 2 if the NVR missed it and it waits for the NVR to listen again, 4 if it was logged as missed
// already.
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
  if ((int64_t)t >= (int64_t)CAM_CLOCK_VALID_AFTER) storage_.writeFile(ALIVE_FILE, out, sizeof(out));
}

// While the hub is off its network, nothing reaches the NVR. Someone may be keeping it off on purpose.
void CamAlarm::networkLost(uint32_t seconds) {
  hubEvent(CAM_EVENT_NETWORK_LOST, "", seconds, camEventMessage(CAM_EVENT_NETWORK_LOST, cfg_.hostName, "", seconds, false));
}

// The main network is where the NVR is meant to be: off it, alerts may not reach it, so each move is told at once.
void CamAlarm::backupNetwork(bool on, const std::string& name) {
  hubEvent(CAM_EVENT_BACKUP_NETWORK, name, CAM_AGE_UNKNOWN, camEventMessage(CAM_EVENT_BACKUP_NETWORK, cfg_.hostName, name, CAM_AGE_UNKNOWN, !on), on);
}

// Told at once: the saved networks changed, which nobody did by hand.
void CamAlarm::networksSwapped(const std::string& main) {
  hubEvent(CAM_EVENT_NETWORKS_SWAPPED, main, CAM_AGE_UNKNOWN,
           camEventMessage(CAM_EVENT_NETWORKS_SWAPPED, cfg_.hostName, main, CAM_AGE_UNKNOWN, false));
}

// A faked time could move quiet hours over an alert, so a reading refused for it is the hub's problem to report.
void CamAlarm::timeRefused(int64_t stepS) {
  std::string detail = (stepS > 0 ? "+" : "") + std::to_string((long long)stepS) + " s";
  hubEvent(CAM_EVENT_TIME_REFUSED, detail, CAM_AGE_UNKNOWN, camEventMessage(CAM_EVENT_TIME_REFUSED, cfg_.hostName, detail, CAM_AGE_UNKNOWN, false));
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
  hubEvent(CAM_EVENT_WAITING_CLEARED, detail, CAM_AGE_UNKNOWN,
           camEventMessage(CAM_EVENT_WAITING_CLEARED, cfg_.hostName, detail, CAM_AGE_UNKNOWN, false));
  return n;
}

// Logged once the network is up, and once the clock is set or has had long enough to be.
void CamAlarm::noteHubStart(uint32_t now) {
  time_t t = chip_->wallTime();
  bool clockOk = t >= CAM_CLOCK_VALID_AFTER;
  if (startNoted_ || !networkSeen_ || (!clockOk && now - beganAt_ < CAM_START_CLOCK_WAIT_MS)) return;
  startNoted_ = true;
  bool offKnown = clockOk && lastAlive_ >= CAM_CLOCK_VALID_AFTER && t >= lastAlive_ && (int64_t)(t - lastAlive_) < (int64_t)CAM_AGE_UNKNOWN;
  uint32_t off = offKnown ? (uint32_t)(t - lastAlive_) : CAM_AGE_UNKNOWN;
  // The detail, kept in the history in English and translated where it is shown: why, and the firmware it runs now if
  // that changed. The message says what it ran before too, and how many notifications the restart lost, which nothing
  // else would show.
  std::string reason = cfg_.startReason.empty() ? std::string("unknown") : cfg_.startReason;
  if (cfg_.firmwareChanged && !cfg_.firmwareVersion.empty()) reason = camStartDetail(reason, cfg_.firmwareVersion);
  std::string message = camEventMessage(CAM_EVENT_HUB_STARTED, cfg_.hostName, reason, off, false);
  if (cfg_.firmwareChanged && !cfg_.firmwareBefore.empty()) message += camText("; it ran {0} before", {cfg_.firmwareBefore});
  if (cfg_.notificationsLost)
    message += camText("; {0} notifications waiting to be sent were lost with the restart", {std::to_string(cfg_.notificationsLost)});
  hubEvent(CAM_EVENT_HUB_STARTED, reason, off, message, !cfg_.startPlanned);
  // A crash loop otherwise shows only as the hub missing for a moment now and then. The starts are counted from the
  // history, so it needs the clock.
  if (cfg_.startPlanned || !clockOk) return;
  int starts = 0;
  for (int n = 0; n < log_.count(); n++) {
    const CamEvent& e = log_.recent(n);
    starts += e.kind == CAM_EVENT_HUB_STARTED && e.active && e.received >= t - 3600;
  }
  if (starts < RESTART_LOOP_STARTS) return;
  std::string detail = std::to_string(starts) + " times in an hour";
  hubEvent(CAM_EVENT_RESTART_LOOP, detail, CAM_AGE_UNKNOWN, camEventMessage(CAM_EVENT_RESTART_LOOP, cfg_.hostName, detail, CAM_AGE_UNKNOWN, false));
}

#ifdef CAM_TEST_HOOKS
void CamAlarm::setNvrGoneMs(uint32_t ms) {
  nvrGoneMs_ = ms;
  nvrSeenAt_ = millis_();
  nvrGone_ = false;
}
#endif

// A pending check is saved with the report that started its alert, not on its own, so an alert costs one write. One
// cleared since is still in the file; after a power cut it replays, which is a false alert rather than a missed one.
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
    if (nvrGone_) hubEvent(CAM_EVENT_NVR_BACK, "", CAM_AGE_UNKNOWN, camEventMessage(CAM_EVENT_NVR_BACK, cfg_.hostName, "", CAM_AGE_UNKNOWN, false));
    nvrGone_ = false;
  } else if (!nvrGone_ && now - nvrSeenAt_ >= nvrGoneMs_) {
    hubEvent(CAM_EVENT_NVR_GONE, "", CAM_AGE_UNKNOWN, camEventMessage(CAM_EVENT_NVR_GONE, cfg_.hostName, "", CAM_AGE_UNKNOWN, false));
    nvrGone_ = true;  // after, so one that ran out of memory is tried again
  }
  notGot_.clear();
  delivery_.check(now, [&](uint32_t at) { return outside_.nvrToldSince(at); }, notGot_);
  for (const CamDeliveryWatch::Missed& m : notGot_) {
    waitingDirty_ = true;
    if (!m.log || !table_.slotOf(m.id).used) continue;  // a replay that failed again waits again, without a second entry
    SensorReport r;
    r.battery = table_.healthOf(m.id).battery;
    r.active = true;
    logEvent(m.id, r, m.delayed, CAM_EVENT_NOT_DELIVERED);
    outside_.notifyHook(m.id, CAM_EVENT_NOT_DELIVERED, m.delayed);
  }
}

void CamAlarm::healthAlert(int id, CamEventKind kind, uint32_t now) {
  SensorReport r;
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

// present: the report shows the sensor is there now. One that may have been recorded and played back still raises its
// alert, as a false alert is better than a missed one, but says nothing of the node being there or of its battery.
bool CamAlarm::applyReport(int id, const SensorReport& r, uint32_t now, bool present) {
  if (id < 1 || id > sensors_.count()) return false;
  Health& h = table_.healthOf(id);
  if (present) {
    h.heard = true;
    h.heardAt = now;
    h.silent = false;
  }
  bool batteryWentLow = false;
  if (present && r.battery != CAM_BATTERY_UNKNOWN) {  // a report without a reading must not erase the last one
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
  // A clear report does not end the alert early, for the same reason: the alert ends when its hold runs out.
  // Repeats and heartbeats that change nothing would push real events out of the log.
  // An activation is logged unless it only repeats one whose alert is still running; a sensor that never reports clear
  // still has each new alert logged.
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

// A live alert must not share its NVR record with a past event, which would weave a stale picture into the recording of
// something happening now. The past event stops and goes back in the queue, to play in full once the live one is over.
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
void CamAlarm::queueDelayed(int id, const SensorReport& r, uint32_t now) {
  const Slot& s = table_.slotOf(id);
  bool known = r.age != CAM_AGE_UNKNOWN && r.age < 1000000;  // the millisecond clock covers 49 days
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

void CamAlarm::espNowReport(const uint8_t mac[6], const uint8_t* data, int len, int8_t rssi, uint8_t sealed) {
  if (!sealed && len >= 1 && (data[0] == CAM_SEALED || data[0] == CAM_SEALED_OLD)) {
    sealedPacket(mac, data, len, rssi);
    return;
  }
  if (len >= 1 && data[0] == CAM_NODE_INFO) {
    nodeInfoPacket(mac, data, len);
    return;
  }
  SensorReport r;
  if (!parseSensorPacket(data, len, r)) return;
  // A paired node signs with its own key, and only that key is accepted from it; the others share the ESP-NOW key.
  int id = table_.findSlot(mac, r.input);
  Node* node = id ? &table_.nodeOf(id) : nullptr;
  const std::string& key = table_.keyFor(node);
  CamPacketCheck check = camCheckPacket(mac, data, len, key, r);
  if (check == CAM_PACKET_INVALID) return;
  if (id == 0) {  // listed only when correctly signed, so made-up senders cannot push a real new node off the page
    if (check == CAM_PACKET_SIGNED) table_.noteUnknown(mac, r.input, rssi, millis_());
    return;
  }
  Health& h = table_.healthOf(id);
  // The report number is never a reason to refuse a correctly signed report: a sensor that restarts its count must
  // not lose an alert.
  if (check == CAM_PACKET_BAD_SIGNATURE) return refuseSignature(id);
  noteSignal(id, rssi);
  node->sealed = sealed != 0;
  // A report recorded and played back would otherwise keep a stolen node looking alive. A paired node echoes the number
  // from the hub's last confirmation; one that does not is asked to prove it is there, with a new number. Nodes on the
  // shared key are taken at their word, as they have no such number.
  bool present = !node->paired || (r.fresh && (r.fresh == node->fresh || r.fresh == node->freshBefore));
  // A resend repeats the report a moment later, and the hub ignores it. Only a short while, so a restarted sensor that
  // happens to reuse the last number is still heard.
  uint32_t now = millis_();
  bool resend = h.counterSeen && h.counter == r.counter && h.counterActive == r.active && now - h.counterAt < CAM_RESEND_WINDOW_MS;
  // Asked to blink: a report with the number sent along with that shows the node got it, and blinked.
  if (node->findAsked && node->findSent && r.fresh && r.fresh == node->findFresh) {
    node->findAsked = false;
    node->found = true;
    node->foundAt = now;
  }
  if (!resend && r.active && present) {  // the info that follows says how long it took
    node->alertTimeDue = true;
    node->alertAt = now;
  }
  // The test alert the node was asked for: it carries the number sent with that ask, and goes as the hub's own test
  // alert does, logged and sent as a test, and checked as delivered.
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
  // Confirmed once it is on storage, so a power cut cannot lose an alert its sensor has stopped resending. Again for a
  // resend, whose sender evidently missed the first confirmation. poll() saves all that arrived together, then sends.
  // A sealed report is confirmed sealed, as the confirmation repeats what it said, and in the form it came in, so a node
  // from before the present form can read it.
  if (confirmCount_ < MAX_CONFIRMATIONS) {
    Confirmation& slot = confirmations_[confirmCount_++];
    memcpy(slot.mac, mac, 6);
    CamForNode extra = forNode(id);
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
    // Without a number saved as reserved, the confirmation goes signed instead, which every node takes too: it shows
    // what the report said, but a number used twice would show far more.
    uint32_t number = 0;
    if (sealed && takeSeal(number)) {
      uint8_t body[S2O_CONFIRMATION_BODY_MAX];
      int len = camConfirmationBody(r, extra, body);
      slot.len = (uint8_t)camSeal(mac, number, body, len, key, true, slot.message, sealed == CAM_SEALED_OLD);
    } else {
      slot.len = (uint8_t)camConfirmationInto(mac, r, extra, key, slot.message);
    }
  }
  // After the confirmation is queued, as this may need memory, and an alert must not wait on it.
  if (!resend && present && r.battery != CAM_BATTERY_UNKNOWN) noteBattery(id, r.battery);
  if (present && rssi != 0) noteSignalHour(id, rssi);
}

// Its signal over each hour, and at the first report of a later hour, the hour before goes to signal.txt in its folder.
// Needs the clock. Anything that runs out of memory here only loses that hour.
void CamAlarm::noteSignalHour(int id, int8_t rssi) {
  time_t t = chip_->wallTime();
  if (t < CAM_CLOCK_VALID_AFTER) return;
  Node& node = table_.nodeOf(id);
  int64_t hour = (int64_t)t / CAM_SIGNAL_HOUR_S * CAM_SIGNAL_HOUR_S;
  if (hour != node.signalHour && node.signalCount) {
    try {
      std::string path = camMacText(node.mac) + "/signal.txt", text;
      std::vector<CamSignalPoint> points;
      if (!storage_.readFile(path, text, 8192) || !camParseSignalLog(text, points)) points.clear();
      CamSignalPoint p;
      p.t = node.signalHour;
      p.average = (int8_t)(node.signalSum / node.signalCount);
      p.weakest = node.signalWeakest;
      camAddSignalPoint(points, p);
      text = camSignalLogText(points);
      storage_.writeFile(path, text.data(), text.size());
      // Far below its own usual for hours in a row: something new in the way, or the node moved. Its alerts may then
      // not get through, so it is sent, once, until the signal is back near its usual.
      int usual = camSignalUsual(points);
      node.signalUsual = (int8_t)usual;
      node.signalLowHours = usual && p.average <= usual - CAM_SIGNAL_DROP_DB ? (uint8_t)(node.signalLowHours + 1) : 0;
      if (node.signalLowHours >= CAM_SIGNAL_DROP_HOURS && !node.signalDropped) {
        node.signalDropped = true;
        nodeEvent(id, CAM_EVENT_SIGNAL_DROPPED, true);
      } else if (node.signalDropped && usual && p.average >= usual - CAM_SIGNAL_BACK_DB) {
        node.signalDropped = false;
      }
    } catch (const std::bad_alloc&) {
      failures_.note();
    }
    node.signalCount = 0;
  }
  if (hour != node.signalHour) {
    node.signalHour = hour;
    node.signalSum = 0;
    node.signalCount = 0;
    node.signalWeakest = 0;
  }
  if (node.signalCount < 0xFFFF) {
    node.signalSum += rssi;
    node.signalCount++;
    if (!node.signalWeakest || rssi < node.signalWeakest) node.signalWeakest = rssi;
  }
}

bool CamAlarm::setWalkTest(const uint8_t mac[6], uint32_t until) {
  Node* node = table_.nodeByMac(mac);
  if (node) node->walkUntil = until;
  return node != nullptr;
}

bool CamAlarm::setPlacing(const uint8_t mac[6], bool on) {
  Node* node = table_.nodeByMac(mac);
  if (node) node->placeUntil = on ? (millis_() + CAM_PLACE_MS) | 1 : 0;  // never 0, which means not
  return node != nullptr;
}

bool CamAlarm::setFinding(const uint8_t mac[6], bool on) {
  Node* node = table_.nodeByMac(mac);
  if (!node) return false;
  node->findAsked = on;
  node->findSent = false;
  return true;
}

bool CamAlarm::setNodeTest(const uint8_t mac[6], bool on) {
  Node* node = table_.nodeByMac(mac);
  if (!node) return false;
  node->testAsked = on;
  node->testSent = false;
  return true;
}

int CamAlarm::placingLeftS(const Node& node) const {
  int32_t left = (int32_t)(node.placeUntil - millis_());
  return node.placeUntil && left > 0 ? (left + 999) / 1000 : 0;
}

int CamAlarm::faultsToday(const Node& node) const {
  int n = 0;
  for (int i = 0; i < node.faults && i < Node::FAULTS_KEPT; i++) n += millis_() - node.faultsAt[i] < CAM_FAULTS_WITHIN_MS;
  return n;
}

void CamAlarm::updateAsked(int id, uint32_t size) {
  Node& node = table_.nodeOf(id);
  node.updating = true;
  node.updateAt = millis_();
  node.updateSize = size;
}

// A node fetches from the start each time, so an offset of 0, or one before the last, is a fetch beginning again.
void CamAlarm::updateReached(int id, uint32_t offset, uint32_t end) {
  Node& node = table_.nodeOf(id);
  node.updateEnd = end;
  uint32_t now = millis_();
  if (offset == 0 || offset < node.updateOffset) {
    node.updateFrom = offset;
    node.updateBegan = now;
    node.updateMovedAt = now;
  } else if (offset > node.updateOffset) {
    node.updateMovedAt = now;
  }
  node.updateOffset = offset;
}

// Counted, and shown on the Nodes and pairing page: a node that keeps failing has a wrong key, or someone is trying keys.
void CamAlarm::refuseSignature(int id) {
  table_.healthOf(id).refused++;
  table_.healthOf(id).refusal = "wrong signature";
}

// From the chip's random source. Where there is none, as in the unit tests, a count and the time, mixed: not secret,
// but never the same twice in a row, which is what proves a report is not a recording.
uint32_t CamAlarm::freshNumber() {
  uint32_t x;
  if (chip_->random32(x) && x) return x;
  x = ++freshCount_ * 2654435761u ^ millis_() ^ 0x9E3779B9u;
  x ^= x >> 16;
  x *= 0x85EBCA6Bu;
  x ^= x >> 13;
  return x ? x : 1;  // 0 means none
}

// Only a node the hub knows can be opened, with its key; inside is a report or node info, handled as if sent plain.
void CamAlarm::sealedPacket(const uint8_t mac[6], const uint8_t* data, int len, int8_t rssi) {
  int id = table_.findNode(mac);
  if (!id) return;
  uint8_t inner[CAM_SEALED_MAX_INNER + CAM_SIGNATURE_LEN];
  bool old = false;
  int n = camOpenSealed(mac, data, len, table_.keyFor(&table_.nodeOf(id)), false, inner, sizeof(inner), &old);
  if (n < 0) return refuseSignature(id);
  if (n == 0 || (inner[0] != CAM_REPORT && inner[0] != CAM_NODE_INFO)) return;
  espNowReport(mac, inner, n, rssi, old ? CAM_SEALED_OLD : CAM_SEALED);
}

// What a node gets with each confirmation: the hub's time, its settings from the page, a walk test, and whether a
// firmware update is ready. No heap, as it is part of confirming an alert.
CamForNode CamAlarm::forNode(int id) const {
  const Slot& s = table_.slotOf(id);
  const Node& node = table_.nodeOf(id);
  CamForNode e;
  time_t t = chip_->wallTime();
  if (t >= CAM_CLOCK_VALID_AFTER) e.hubTime = (uint32_t)t;
  e.everyS = node.settings.everyS;
  // Repeats must come more often than the alert lasts, or the alert would lapse between them: below the shortest hold
  // of the node's sensors.
  uint32_t repeat = node.settings.repeatS;
  for (int i = 0; repeat && i < CAM_MAX_SENSORS; i++) {
    if (!table_.slotOf(i + 1).used || memcmp(table_.slotOf(i + 1).mac, s.mac, 6) != 0) continue;
    uint32_t hold = holdFor(i + 1) / 1000;
    if (repeat >= hold) repeat = hold > 1 ? hold - 1 : 1;
  }
  e.repeatS = (uint16_t)repeat;
  e.walkUntil = e.hubTime && node.walkUntil > e.hubTime ? node.walkUntil : 0;
  e.update = updateReady(id);
  // Hardware set on the page that the node does not run yet. Only to a node that says what it runs: one from before
  // hardware settings would not know to ask.
  e.hardware = node.settings.hwSet && node.info.hasHardware && !(node.info.hardware == node.settings.hw);
  e.place = placingLeftS(node) > 0;
  e.find = node.findAsked;
  e.readsExtras = true;
  e.longRange = node.settings.longRange == CAM_LONG_RANGE_ALWAYS;
  e.longRangeAllowed = node.settings.longRange == CAM_LONG_RANGE_AUTO;
  e.more = node.info.takesMore;
  e.testAlert = e.more && node.testAsked;
  e.fresh = node.fresh;
  return e;
}

// Offered while the node runs another version, unless it already tried this one and had it undone, or is saving its
// battery: an update keeps it awake for a minute or so.
bool CamAlarm::updateReady(int id) const {
  const CamNodeInfo& info = table_.nodeOf(id).info;
  const CamNodeImage* f = images_.forChip(info.chip);
  if (!f || info.version.empty() || info.version == f->version || info.refused == f->number || info.saving) return false;
  // Tried on one node first: the others wait until it has run it for a day, by the hub's clock, and is still well.
  time_t t = chip_->wallTime();
  if (f->pilot == camMacText(table_.slotOf(id).mac)) return true;
  return f->passed(t >= CAM_CLOCK_VALID_AFTER ? (uint32_t)t : 0) && !pilotTrouble(*f);
}

// The day alone says nothing of the pilot: one the firmware broke goes silent, and a day later every node would get it.
// So it must still be on the hub, still run it, not have had it undone, and be heard, not silent, as the others go on.
const char* CamAlarm::pilotTrouble(const CamNodeImage& f) const {
  uint8_t mac[6];
  if (f.pilot.empty()) return nullptr;
  int id = camParseMac(f.pilot, mac) ? table_.findNode(mac) : 0;
  if (!id) return "gone";
  const CamNodeInfo& info = table_.nodeOf(id).info;
  if (info.refused == f.number) return "undone";
  if (!f.pilotRan) return nullptr;  // its day has not begun, so there is nothing to hold yet
  if (info.version != f.version) return "not-running";
  bool heard = false, silent = true;  // silent: every sensor of it is
  for (int i = 1; i <= CAM_MAX_SENSORS; i++) {
    const Slot& s = table_.slotOf(i);
    if (!s.used || memcmp(s.mac, mac, 6) != 0) continue;
    heard = heard || table_.healthOf(i).heard;
    silent = silent && table_.healthOf(i).silent;
  }
  return silent ? "silent" : !heard ? "not-heard" : nullptr;
}

// A reading every few hours goes to battery.txt in the node's folder, and from those comes how long the battery will last.
// Needs the clock. Anything that runs out of memory here only skips this reading.
void CamAlarm::noteBattery(int id, uint8_t percent) {
  time_t t = chip_->wallTime();
  Node& node = table_.nodeOf(id);
  if (t < CAM_CLOCK_VALID_AFTER || (node.batteryAt && t >= node.batteryAt && t - node.batteryAt < CAM_BATTERY_POINT_EVERY_S)) return;
  try {
    std::string path = camMacText(node.mac) + "/battery.txt", text;
    std::vector<CamBatteryPoint> points;
    if (!storage_.readFile(path, text, 8192) || !camParseBatteryLog(text, points)) points.clear();
    bool added = camAddBatteryPoint(points, t, percent);
    if (added) {
      text = camBatteryLogText(points);
      storage_.writeFile(path, text.data(), text.size());
    }
    int days = camBatteryDaysLeft(points);
    node.batteryAt = points.empty() ? t : points.back().t;
    node.daysLeft = days;
    int first = table_.findNode(node.mac);  // logged once for the node, on its first sensor
    if (days >= 0 && days < 7 && !node.runningOut) {
      node.runningOut = true;
      SensorReport r;
      r.battery = percent;
      logEvent(first, r, false, CAM_EVENT_BATTERY_RUNNING_OUT);
      outside_.notifyHook(first, CAM_EVENT_BATTERY_RUNNING_OUT, false);
    } else if (days < 0 || days > 14) {
      node.runningOut = false;
    }
  } catch (const std::bad_alloc&) {
    failures_.note();
  }
}

// Kept on storage only when it changes, so the silent time it sets survives a restart of the hub. A restart for a fault,
// such as a brownout from a weak battery or a bad wire, is logged, as it shows a node failing before it goes silent.
void CamAlarm::nodeInfoPacket(const uint8_t mac[6], const uint8_t* data, int len) {
  int id = table_.findNode(mac);
  if (!id) return;
  CamNodeInfo info;
  Node& node = table_.nodeOf(id);
  CamPacketCheck check = camCheckNodeInfo(mac, data, len, table_.keyFor(&node), info);
  if (check == CAM_PACKET_INVALID) return;
  if (check == CAM_PACKET_BAD_SIGNATURE) return refuseSignature(id);
  // Played back later, info could tell the hub the node reports only every few hours, buying a thief that long before
  // the node is missed. A paired node's info carries the number from the hub's last confirmation, which changes with
  // each report; once a node has sent it, info without it, or with an old one, is a recording and ignored.
  if (node.paired) {
    bool current = info.hasFresh && info.fresh && (info.fresh == node.fresh || info.fresh == node.freshBefore);
    if (info.hasFresh ? !current : node.info.sendsFresh) return;
  }
  info.sendsFresh = node.info.sendsFresh || (node.paired && info.hasFresh);
  // Asked to blink: the node sends its info straight after, with the number from the confirmation that asked.
  if (node.findAsked && node.findSent && info.hasFresh && info.fresh && info.fresh == node.findFresh) {
    node.findAsked = false;
    node.found = true;
    node.foundAt = millis_();
  }
  CamNodeInfo old = node.info;
  if (info.responseMs == CAM_RESPONSE_UNKNOWN) {
    info.responseMs = old.responseMs;
    info.sends = old.sends;
  }
  if (!info.hasExtras) info.lost = old.lost;  // said only to a hub that reads it, and kept
  // The first info after an alert says how long that alert took to reach the hub, and in how many sends.
  uint32_t now = millis_();
  if (node.alertTimeDue && now - node.alertAt < CAM_ALERT_TIME_DUE_MS && info.responseMs != CAM_RESPONSE_UNKNOWN) {
    for (int i = Node::ALERT_TIMES_KEPT - 1; i > 0; i--) node.alertTimes[i] = node.alertTimes[i - 1];
    node.alertTimes[0] = {now, info.responseMs, info.sends};
    if (node.alertTimeCount < Node::ALERT_TIMES_KEPT) node.alertTimeCount++;
  }
  node.alertTimeDue = false;
  node.info = info;
  const CamNodeImage* f = images_.forChip(info.chip);
  // Now running the image it was fetching, or back on its own after trying it: the update is over.
  if (f && (info.version == f->version || info.refused == f->number)) node.updating = false;
  // The node a firmware is tried on first runs it now: its day starts.
  time_t t = chip_->wallTime();
  if (f && f->pilot == camMacText(mac) && info.version == f->version && !f->pilotRan && t >= CAM_CLOCK_VALID_AFTER)
    images_.notePilotRan(info.chip, (uint32_t)t);
  if (info == old) return;
  if (info.longRange != old.longRange) radio_->espNowLongRange(mac, info.longRange);  // it now sends so, and hears so
  camWriteNodeFile(storage_, camMacText(mac), CamNodeFile{node.settings, info});
  bool known = !old.version.empty();  // otherwise this is the first the hub hears, and its restarts are old news
  if (known && info.restarts != old.restarts && camRestartIsFault(info.restart)) {
    for (int i = Node::FAULTS_KEPT - 1; i > 0; i--) node.faultsAt[i] = node.faultsAt[i - 1];
    node.faultsAt[0] = now;
    if (node.faults < Node::FAULTS_KEPT) node.faults++;
    nodeEvent(id, CAM_EVENT_NODE_FAULT, true);
  }
  // Alerts the node held when it lost power never reached the hub: what it saw went unrecorded, so it is sent.
  if (known && info.lost > old.lost) {
    node.lostAt = now;
    node.lostRecently = true;
    nodeEvent(id, CAM_EVENT_NODE_ALERTS_LOST, true);
  }
  // How an update the hub offered ended, so the history says what became of it. Only a failure is sent.
  if (known && f && info.version == f->version && old.version != f->version) {
    node.stoppedFor = 0;
    nodeEvent(id, CAM_EVENT_NODE_UPDATED, false);
  }
  if (known && f && info.refused == f->number && old.refused != f->number) nodeEvent(id, CAM_EVENT_NODE_UPDATE_UNDONE, true);
}

// A node's own event, logged on its first sensor with the battery it last said, and sent if send.
void CamAlarm::nodeEvent(int id, CamEventKind kind, bool send) {
  SensorReport r;
  r.battery = table_.healthOf(id).battery;
  logEvent(id, r, false, kind);
  if (send) outside_.notifyHook(id, kind, false);
}

// See CamJamWatch. Only nodes that say how often they report, or are told to, that have reported since the hub started,
// and that are not silent already, which a node gone for longer is.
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
  hubEvent(CAM_EVENT_JAMMING, detail, CAM_AGE_UNKNOWN, camEventMessage(CAM_EVENT_JAMMING, cfg_.hostName, detail, CAM_AGE_UNKNOWN, false));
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
    SensorReport r;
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
  // Played to an NVR that is not listening, one would only be logged as missed and wait again: after a power cut that
  // is every one, as the hub is back before the NVR reconnects.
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

// The next number for a sealed message, which seals one message for good: used twice under a node's key, it would show
// both messages and let others be forged. So a number is used only once the block it is in is saved as reserved, and a
// start goes on after the last block saved. When a block cannot be saved, there is no number: the caller sends the
// message signed instead, and each later message tries the save again.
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
