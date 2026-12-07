// CamWeb: the event history, and what the Events, Overview and status pages read.
#include "cam_web_server.h"
#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <new>
#include "cam_auth.h"
#include "cam_board_rules.h"
#include "cam_frames.h"
#include "cam_net.h"
#include "cam_soap.h"
#include "cam_server_internal.h"

void camCopyText(char* out, size_t size, const char* text) {
  if (!size) return;
  size_t len = strlen(text);
  size_t n = len < size - 1 ? len : size - 1;
  if (n < len)
    while (n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80) n--;  // text[n] continues a character, so stop before that character starts
  memcpy(out, text, n);
  out[n] = 0;
}

// One event of the Events page's list.
static void eventJson(std::string& out, const CamEvent& e, const std::string& camera) {
  CamJson j(out);
  bool clockOk = e.received >= CAM_CLOCK_VALID_AFTER;
  bool ageKnown = e.age != S2O_AGE_UNKNOWN;
  bool hub = strcmp(e.sensor, "hub") == 0;
  j.object().str("sensor", e.sensor).str("name", hub ? "" : e.text).str("event", camEventName(e.kind, e.active, e.delayed));
  if (hub) j.str("detail", e.text);
  if (!camera.empty()) j.str("camera", camera);  // the sensor's camera as it is set now
  j.num("kind", e.kind).flag("active", e.active).flag("delayed", e.delayed);
  j.str("received", clockOk, clockOk ? iso(e.received) : std::string());
  j.str("happened", clockOk && ageKnown, clockOk && ageKnown ? iso(e.received - (time_t)e.age) : std::string());
  j.num("age_s", ageKnown, e.age).num("battery", e.battery != S2O_BATTERY_UNKNOWN, e.battery);
  if (e.kind == CAM_EVENT_HUB_STARTED || e.kind == CAM_EVENT_NETWORK_LOST) j.num("off_s", e.offS != S2O_AGE_UNKNOWN, e.offS);
  j.array("targets");
  for (int i = 0; i < e.targetCount; i++)
    j.object()
        .num("distance_cm", e.targets[i].distanceCm != S2O_DISTANCE_UNKNOWN, e.targets[i].distanceCm)
        .num("direction", e.targets[i].direction)
        .end();
  j.end().end();
}

const std::string& CamWeb::cameraOf(const CamEvent& e) const {
  static const std::string none;
  int id = strcmp(e.sensor, "hub") == 0 ? 0 : table_.slotForPath(e.sensor);
  return id ? table_.slotOf(id).settings.camera : none;
}

// Measured an event at a time first, then built at its exact size, so it needs one block no larger than itself.
std::string CamWeb::eventsJson(bool* whole) {
  int count = alarm_.log().count() < CamEventLog::RECENT ? alarm_.log().count() : CamEventLog::RECENT;
  size_t sizes[CamEventLog::RECENT];
  std::string one;
  for (int n = 0; n < count; n++) {
    one.clear();
    eventJson(one, alarm_.log().recent(n), cameraOf(alarm_.log().recent(n)));
    sizes[n] = one.size();
  }
  auto total = [&](int shown) {  // the brackets, the line break and the commas too
    size_t bytes = 3;
    for (int n = 0; n < shown; n++) bytes += sizes[n] + (n ? 1 : 0);
    return bytes;
  };
  int shown = count;
  while (shown > 0 && !roomFor(total(shown))) shown /= 2;  // the newest that fit in the memory there is
  if (whole) *whole = shown == count;
  std::string out;
  out.reserve(total(shown));
  out += '[';
  for (int n = 0; n < shown; n++) {
    if (n) out += ',';
    eventJson(out, alarm_.log().recent(n), cameraOf(alarm_.log().recent(n)));
  }
  out += "]\n";
  return out;
}

std::string CamWeb::eventsTag() const {
  uint32_t h = 2166136261u;  // FNV-1a over the newest event: with the count of events added, it changes with the list
  if (alarm_.log().count()) {
    uint8_t r[CAM_EVENT_RECORD];
    camEventEncode(alarm_.log().recent(0), r);
    for (uint8_t b : r) h = (h ^ b) * 16777619u;
  }
  for (int id = 1; id <= CAM_MAX_SENSORS; id++)  // the list shows each sensor's camera as it is set now
    if (table_.slotOf(id).used)
      for (char ch : table_.slotOf(id).settings.camera) h = (h ^ (uint8_t)ch) * 16777619u;
  char tag[32];
  snprintf(tag, sizeof(tag), "\"%u-%08x\"", (unsigned)alarm_.log().added(), (unsigned)h);
  return tag;
}

// The overview page: what someone checking the hub wants at a glance.
std::string CamWeb::overviewJson(uint32_t now) {
  long long left = alarm_.disarmSecondsLeft(now);
  CamArmMode mode = alarm_.armMode();
  const CamEvent* last = nullptr;  // the newest alert, whatever became of it
  for (int n = 0; n < alarm_.log().count() && !last; n++) {
    const CamEvent& e = alarm_.log().recent(n);
    bool alert = (e.kind == CAM_EVENT_REPORT && e.active) || e.kind == CAM_EVENT_QUIET_ALERT || e.kind == CAM_EVENT_DISARMED_ALERT ||
                 e.kind == CAM_EVENT_HOME_ALERT || e.kind == CAM_EVENT_TEST_ALERT || e.kind == CAM_EVENT_NOT_DELIVERED;
    if (alert) last = &e;
  }
  return jsonObject([&](CamJson& j) {
    j.str("mode", camArmModeName(mode)).flag("timed", mode == CAM_DISARMED && alarm_.disarmedUntil());
    j.num("left_s", left >= 0, left).array("active");
    for (int id = 1; id <= alarm_.board().count(); id++)
      if (table_.slotOf(id).used && alarm_.board().active(id))
        j.object().str("sensor", table_.slotName(id)).str("name", table_.slotOf(id).name).flag("past", alarm_.board().pastEvent(id)).end();
    // Visible reasons the NVR may not listen: its address is off the joined network, or the fixed address is for another.
    CamJoined where;
    bool joined = radio_->joined(where);
    uint32_t nvr = events_.nvrIp().empty() ? 0 : inet_addr(events_.nvrIp().c_str());
    bool elsewhere = joined && nvr && !camSameNetwork(where.ip, where.mask, nvr);
    j.end().object("nvr").flag("set", !events_.nvrIp().empty()).flag("listening", nvrListening(now)).num("streams", video_.streamCount());
    j.str("ip", events_.nvrIp()).flag("elsewhere", elsewhere);
    j.num("waiting", alarm_.waitingCount()).end();
    j.str("mqtt", mqtt_.state())
        .object("webhook")
        .flag("set", !webhook_.settings().url.empty())
        .str("last", webhook_.result())
        .end()
        .object("telegram")
        .flag("set", webhook_.telegramOn())
        .str("last", webhook_.telegramResult())
        .end()
        .object("check")
        .flag("set", webhook_.checkIn().on())
        .flag("sent", webhook_.checkIn().sentAny())
        .flag("ok", webhook_.checkIn().lastOk())
        .str("last", webhook_.checkIn().result())
        .end()
        .array("problems");
    for (int id = 1; id <= alarm_.board().count(); id++) {
      const Health& h = table_.healthOf(id);
      if (!table_.slotOf(id).used) continue;
      // Until its hardware is chosen, a node runs its built-in default, which may not match what is wired.
      const CamSensorTable::Node& node = table_.nodeOf(id);
      bool unchosen = node.info.hasHardware && node.info.hardware.number == 0 && !node.settings.hwSet && !node.settings.hwOk;
      const char* problem = h.silent           ? "silent"
                            : h.lowBattery     ? "low battery"
                            : node.notCharging ? "not charging"
                            : node.solarLow    ? "battery to run low"
                            : h.weak           ? "weak signal"
                            : h.refused        ? "messages refused"
                            : unchosen         ? "hardware not chosen"
                                               : nullptr;
      if (problem) j.object().str("sensor", table_.slotName(id)).str("name", table_.slotOf(id).name).str("problem", problem).end();
    }
    j.end().array("muted");  // the sensors whose messages are muted from Telegram, and for how long more
    for (int id : webhook_.muted(now))
      j.object().str("sensor", table_.slotName(id)).str("name", table_.slotOf(id).name).num("left_s", webhook_.mutedLeftS(id, now)).end();
    j.end();
    // The radio nodes, paired or heard over ESP-NOW, at a glance: how many are well, and what the others have.
    bool silent[CAM_MAX_SENSORS], low[CAM_MAX_SENSORS] = {false}, weak[CAM_MAX_SENSORS] = {false}, has[CAM_MAX_SENSORS] = {false},
                                  nodeHeard[CAM_MAX_SENSORS] = {false};
    for (bool& b : silent) b = true;
    for (int id = 1; id <= alarm_.board().count(); id++) {
      const CamSensorTable::Slot& s = table_.slotOf(id);
      int n = s.node - 1;
      if (!s.used || n < 0 || n >= CAM_MAX_SENSORS) continue;
      const Health& h = table_.healthOf(id);
      has[n] = true;
      silent[n] = silent[n] && h.silent;
      nodeHeard[n] = nodeHeard[n] || h.heard;
      low[n] = low[n] || h.lowBattery;
      weak[n] = weak[n] || h.weak;
    }
    int nodes = 0, fine = 0, unheard = 0, silentN = 0, lowN = 0, weakN = 0, updating = 0, restarting = 0, runningOut = 0, signalDropped = 0,
        lostAlerts = 0, notCharging = 0;
    for (int n = 0; n < CAM_MAX_SENSORS; n++) {
      const CamSensorTable::Node& node = table_.nodeAt(n + 1);
      if (!node.used || !has[n] || (!node.paired && node.info.version.empty())) continue;  // an HTTP sensor's folder
      nodes++;
      silentN += silent[n];
      lowN += low[n];
      weakN += weak[n];
      updating += node.updating;
      // A fault restart today often precedes a failing battery or wire; a battery with under a month left needs buying.
      bool faulty = alarm_.faultsToday(node) > 0, ending = !low[n] && ((node.daysLeft >= 0 && node.daysLeft < 30) || node.solarLow);
      bool uncharged = node.notCharging;                                        // its solar panel did not charge it on sunny days
      bool dropped = !silent[n] && node.signalDropped;                          // far below its own usual: something in the way, or it was moved
      bool lost = node.lostRecently && now - node.lostAt < CAM_ALERT_TIMES_MS;  // lost alerts as its power went, this week
      restarting += faulty;
      runningOut += ending;
      notCharging += uncharged;
      signalDropped += dropped;
      lostAlerts += lost;
      // Not heard, by this start or the last, is not well: nothing says it is there at all.
      unheard += !nodeHeard[n];
      fine += nodeHeard[n] && !silent[n] && !low[n] && !weak[n] && !faulty && !ending && !dropped && !lost && !uncharged;
    }
    j.object("nodes").num("count", nodes).num("fine", fine).num("unheard", unheard).num("silent", silentN).num("lowBattery", lowN).num("weak", weakN);
    j.num("updating", updating)
        .num("restarting", restarting)
        .num("runningOut", runningOut)
        .num("notCharging", notCharging)
        .num("signalDropped", signalDropped)
        .num("lostAlerts", lostAlerts)
        .end();
    if (last) {
      bool clockOk = last->received >= CAM_CLOCK_VALID_AFTER;
      j.object("last").str("sensor", last->sensor).str("name", last->text).str("event", camEventName(last->kind, last->active, last->delayed));
      j.str("received", clockOk, clockOk ? iso(last->received) : std::string()).end();
    } else {
      j.null("last");
    }
    j.num("dropped", memoryFailures()).num("uptime_s", now / 1000).flag("storageFailed", cfg_.storageFailed);
    std::string backup;
    uint32_t backupS = 0;
    bool onBackup = radio_->onBackupNetwork(backup, backupS);
    j.object("network").flag("backup", onBackup).str("name", backup).num("for_s", onBackup, backupS);
    j.str("joined", where.network).str("fixedFor", where.fixedFor).end();
    // For the Overview's checklist: what must be right before the hub can be trusted.
    time_t t = chip_->wallTime(), lastTest = alarm_.lastTestAt();
    for (int n = 0; n < alarm_.log().count(); n++)
      if (alarm_.log().recent(n).kind == CAM_EVENT_TEST_ALERT && alarm_.log().recent(n).received > lastTest)
        lastTest = alarm_.log().recent(n).received;
    bool clockOk = t >= CAM_CLOCK_VALID_AFTER, heard = false;
    for (int id = 1; id <= alarm_.board().count(); id++) heard = heard || (table_.slotOf(id).used && table_.healthOf(id).heard);
    bool setupPassword = !cfg_.setupPasswordHash.empty() && camSameText(camSha1(webPassword_), cfg_.setupPasswordHash);
    bool testKnown = clockOk && lastTest >= CAM_CLOCK_VALID_AFTER && lastTest <= t;
    j.object("ready").flag("password", !webPassword_.empty() && !setupPassword).flag("clock", clockOk).flag("heard", heard);
    j.flag("notify", webhook_.sending() || !mqtt_.settings().host.empty()).flag("daily", webhook_.sending() && webhook_.settings().dailyMinute >= 0);
    j.flag("outside", webhook_.checkIn().on() && webhook_.checkIn().lastOk());
    j.num("testAgo_s", testKnown, (long long)(t - lastTest));
    bool recordedKnown = clockOk && recordedAt_ >= CAM_CLOCK_VALID_AFTER && recordedAt_ <= (int64_t)t;
    j.num("recordedAgo_s", recordedKnown, (long long)(t - recordedAt_));
    j.flag("videoLoss", videoLossSet_);  // for production: not one of the steps above, so it never counts as one left
    // A sealed backup within the month, with every node: a hub lost without one means pairing every node again.
    bool backupKnown = clockOk && backupAt_ >= CAM_CLOCK_VALID_AFTER && backupAt_ <= (int64_t)t;
    j.num("backupAgo_s", backupKnown, (long long)(t - backupAt_)).flag("pairedSinceBackup", pairedNodes() > backupPaired_);
    j.end();
  });
}

std::string CamWeb::statusJson(uint32_t now) {
  int known = 0;
  for (int id = 1; id <= alarm_.board().count(); id++) known += table_.slotOf(id).used;
  return jsonObject([&](CamJson& j) {
    j.num("sensors", known).array("active");
    for (int id = 1; id <= alarm_.board().count(); id++)
      if (alarm_.board().active(id)) j.str(table_.slotName(id));
    j.end()
        .num("subscribers", events_.subs().count())
        .num("streams", video_.streamCount())
        .num("delayed_waiting", alarm_.delayedCount())
        .array("heard");
    for (int id = 1; id <= alarm_.board().count(); id++) {
      const Health& h = table_.healthOf(id);
      if (!h.heard) continue;
      j.object()
          .str("sensor", table_.slotName(id))
          .num("last_heard_s", (now - h.heardAt) / 1000)
          .num("battery", h.battery != S2O_BATTERY_UNKNOWN, h.battery)
          .flag("silent", h.silent)
          .end();
    }
    j.end().num("uptime_s", now / 1000).flag("armed", alarm_.armed()).str("mode", camArmModeName(alarm_.armMode()));
  });
}
