#include "cam_events.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <new>
#include "cam_soap.h"
#include "cam_text.h"

static const char LOG[] = "events.log";
static const char LOG_OLD[] = "events-old.log";
static const char CSV_HEADER[] = "received_utc,happened_utc,sensor,name,event,battery_percent,distance_m,direction\n";
static const uint8_t RECORD_VERSION = 1;
static const size_t PENDING_MAX = 128 * CAM_EVENT_RECORD;  // while storage refuses, the oldest waiting ones go first
// Room kept for events waiting to be saved, so logging an alert needs no memory: they are saved on the next pass.
static const size_t PENDING_KEPT = 8 * CAM_EVENT_RECORD;

// Between why the hub started and the firmware it runs now, in a start's detail.
static const char START_NOW[] = ": ";

const char* camEventName(uint8_t kind, bool active, bool delayed) {
  switch (kind) {
    case CAM_EVENT_SILENT: return "went silent";
    case CAM_EVENT_LOW_BATTERY: return "low battery";
    case CAM_EVENT_QUIET_ALERT: return "alert in quiet hours";
    case CAM_EVENT_WEAK_SIGNAL: return "weak signal";
    case CAM_EVENT_NOT_DELIVERED: return delayed ? "delayed alert not delivered" : "alert not delivered";
    case CAM_EVENT_NVR_GONE: return "NVR not listening";
    case CAM_EVENT_NVR_BACK: return "NVR listening again";
    case CAM_EVENT_HUB_STARTED: return "hub started";
    case CAM_EVENT_NETWORK_LOST: return "network lost";
    case CAM_EVENT_DISARMED_ALERT: return "alert while disarmed";
    case CAM_EVENT_ARMED: return "armed";
    case CAM_EVENT_DISARMED: return "disarmed";
    case CAM_EVENT_HOME_ALERT: return "alert while armed home";
    case CAM_EVENT_ARMED_HOME: return "armed home";
    case CAM_EVENT_TEST_ALERT: return "test alert";
    case CAM_EVENT_RESTART_LOOP: return "restarting often";
    case CAM_EVENT_NODE_FAULT: return "node restarted by a fault";
    case CAM_EVENT_BATTERY_RUNNING_OUT: return "battery running out";
    case CAM_EVENT_JAMMING: return "possible jamming";
    case CAM_EVENT_BUSY_SENSOR: return "firing often";
    case CAM_EVENT_TIME_REFUSED: return "time refused";
    case CAM_EVENT_WAITING_CLEARED: return "waiting alerts cleared";
    case CAM_EVENT_BACKUP_NETWORK: return active ? "on backup network" : "back on main network";
    case CAM_EVENT_NODE_UPDATED: return "node updated";
    case CAM_EVENT_NODE_UPDATE_STOPPED: return "node update stopped";
    case CAM_EVENT_NODE_UPDATE_UNDONE: return "node update undone";
    case CAM_EVENT_NODE_ALERTS_LOST: return "node lost alerts";
    case CAM_EVENT_SIGNAL_DROPPED: return "signal dropped";
    case CAM_EVENT_NETWORKS_SWAPPED: return "networks swapped";
    case CAM_EVENT_HEARD_AGAIN: return "heard again";
    case CAM_EVENT_HISTORY_CLEARED: return "history cleared";
    case CAM_EVENT_MUTED: return "messages muted";
    case CAM_EVENT_UNMUTED: return "messages unmuted";
    case CAM_EVENT_WAS_YOU: return "it was you";
    case CAM_EVENT_SOLAR_LOW: return "battery to run low";
    case CAM_EVENT_NOT_CHARGING: return "not charging";
    default: return !active ? "clear" : delayed ? "delayed alert" : "alert";
  }
}

std::vector<const char*> camEventNames() {
  std::vector<const char*> names;
  for (int kind = 0; kind < CAM_EVENT_KIND_COUNT; kind++)
    for (int variant = 0; variant < 4; variant++) {
      const char* name = camEventName((uint8_t)kind, (variant & 1) == 0, (variant & 2) != 0);
      bool seen = false;
      for (const char* n : names) seen = seen || strcmp(n, name) == 0;
      if (!seen) names.push_back(name);
    }
  return names;
}

// The leading number of a detail such as "3 nodes", or -1.
static long long leadingNumber(const std::string& s) {
  long long n = 0;
  size_t i = 0;
  while (i < s.size() && s[i] >= '0' && s[i] <= '9') n = n * 10 + (s[i++] - '0');
  return i ? n : -1;
}

// Where an arm or disarm came from, and for how long: "the web page, for 1 h", in the message's language.
static std::string fromText(const std::string& detail) {
  size_t comma = detail.find(", for ");
  if (comma == std::string::npos) return camText(detail.c_str());
  std::string from = detail.substr(0, comma), time = detail.substr(comma + 6);
  long long n = leadingNumber(time);
  std::string unit = n < 0 ? std::string() : time.substr(std::to_string(n).size());
  std::string said = unit == " min"                      ? camText("{0} min", {std::to_string(n)})
                     : unit == " h"                      ? camText("{0} h", {std::to_string(n)})
                     : unit == " day" || unit == " days" ? camCount(n, "{0} day", "{0} days")
                                                         : time;
  return camText("{0}, for {1}", {camText(from.c_str()), said});
}

// A heading, its icon first, so an alert stands out from news in a chat list, and under it what it means and what to do.
static std::string headed(const char* icon, const std::string& heading, const std::string& body = std::string()) {
  return std::string(icon) + " " + heading + (body.empty() ? std::string() : "\n" + body);
}

std::string camEventMessage(uint8_t kind, const std::string& who, const std::string& detail, uint32_t offS, bool delayed) {
  bool known = offS != S2O_AGE_UNKNOWN;
  const std::string from = detail.empty() ? std::string() : "\n" + camText("Set from {0}.", {fromText(detail)});
  switch (kind) {
    case CAM_EVENT_REPORT:
      return delayed ? headed("🚨", camText("Delayed alert: {0}", {who}), camText("The node sent it late, as it could not reach the hub at first."))
                     : headed("🚨", camText("Alert: {0}", {who}));
    case CAM_EVENT_TEST_ALERT: return headed("🧪", camText("Test alert: {0}", {who}), camText("If the NVR recorded it, all is working."));
    case CAM_EVENT_QUIET_ALERT: return headed("🌙", camText("Alert in quiet hours: {0}", {who}), camText("Logged only, not sent to the NVR."));
    case CAM_EVENT_DISARMED_ALERT: return headed("🔓", camText("Alert while disarmed: {0}", {who}), camText("Logged only, not sent to the NVR."));
    case CAM_EVENT_HOME_ALERT: return headed("🏠", camText("Alert while armed home: {0}", {who}), camText("Logged only, not sent to the NVR."));
    case CAM_EVENT_SILENT:
      return headed("🔇", camText("{0} went silent", {who}), camText("Not heard for a while. Check its battery, or whether it was moved."));
    case CAM_EVENT_HEARD_AGAIN: return headed("✅", camText("{0} is heard again", {who}));
    case CAM_EVENT_HISTORY_CLEARED:
      return headed("🗑️", camText("The event history was cleared"),
                    camText("Every event before this one was deleted, from {0}.", {fromText(detail)}));
    case CAM_EVENT_LOW_BATTERY: return headed("🔋", camText("{0}: low battery", {who}), camText("Replace or charge it soon."));
    case CAM_EVENT_BATTERY_RUNNING_OUT: return headed("🔋", camText("{0}: battery running out", {who}), camText("It will run out within a week."));
    case CAM_EVENT_SOLAR_LOW:
      return headed("🔋", camText("{0}: battery to run low", {who}),
                    camText("With the sunshine forecast for the coming days, its battery will run low. Its page shows when."));
    case CAM_EVENT_NOT_CHARGING:
      return headed("☀️", camText("{0}: not charging", {who}),
                    camText("Its solar panel did not charge it on sunny days. It may be covered, dirty, broken or stolen."));
    case CAM_EVENT_WEAK_SIGNAL:
      return headed("📶", camText("{0}: weak signal", {who}), camText("Its alerts may not get through. Move it or the hub closer."));
    case CAM_EVENT_SIGNAL_DROPPED:
      return headed("📶", camText("{0}: signal dropped", {who}),
                    camText("Far weaker for hours than over its past week: something may be in the way, or it was moved. Its alerts may not get "
                            "through."));
    case CAM_EVENT_NOT_DELIVERED:
      return headed("⚠️", delayed ? camText("Delayed alert not delivered: {0}", {who}) : camText("Alert not delivered: {0}", {who}),
                    camText("The NVR was not listening, so it did not record it."));
    case CAM_EVENT_NVR_GONE:
      return headed("⚠️", camText("The NVR is not listening"), camText("Alerts are not reaching it, so it records nothing for them."));
    case CAM_EVENT_NVR_BACK: return headed("✅", camText("The NVR is listening again"));
    case CAM_EVENT_HUB_STARTED: {
      size_t now = detail.find(START_NOW);  // the firmware it runs now, after why: see camStartDetail
      std::string reason = detail.substr(0, now);
      std::string why = reason.empty() ? std::string() : camText(reason.c_str());
      std::string version = now != std::string::npos            ? detail.substr(now + strlen(START_NOW))
                            : detail.compare(0, 4, "now ") == 0 ? detail.substr(4)
                                                                : "";
      if (now == std::string::npos && !version.empty()) why.clear();  // only the version, as both were too long
      if (!version.empty()) why += (why.empty() ? "" : ", ") + camText("now {0}", {camVersionSaid(version)});
      if (why.empty()) why = camText("unknown");
      std::string body = camText("Why: {0}.", {why});
      if (known) body += "\n" + camText("Off for up to {0}.", {camDurationText(offS)});
      return headed("🔄", camText("The hub started"), body);
    }
    case CAM_EVENT_NETWORK_LOST:
      return headed("📡", camText("The hub was off its Wi-Fi"),
                    camText("For up to {0}. Alerts in that time reach the NVR as past events.",
                            {known ? camDurationText(offS) : std::string(camText("an unknown time"))}));
    case CAM_EVENT_ARMED: return headed("🔒", camText("Armed away"), from.empty() ? std::string() : from.substr(1));
    case CAM_EVENT_ARMED_HOME: return headed("🏠", camText("Armed home"), camText("Interior sensors are logged but not sent to the NVR.") + from);
    case CAM_EVENT_DISARMED: return headed("🔓", camText("Disarmed"), camText("Alerts are logged but not sent to the NVR.") + from);
    case CAM_EVENT_RESTART_LOOP:
      return headed("⚠️", camText("The hub keeps restarting"),
                    camText("{0} times in an hour: something keeps stopping it, so alerts may be missed.", {std::to_string(leadingNumber(detail))}));
    case CAM_EVENT_NODE_FAULT:
      return headed("⚠️", camText("{0}: node restarted by a fault", {who}),
                    camText("Such as a brownout from a weak battery or a bad wire. See the Nodes and pairing page."));
    case CAM_EVENT_NODE_UPDATED: return headed("✅", camText("{0}: node updated", {who}));
    case CAM_EVENT_NODE_UPDATE_STOPPED:
      return headed("⚠️", camText("{0}: node update stopped", {who}),
                    camText("It stopped fetching its firmware before the end, and tries again after a later report."));
    case CAM_EVENT_NODE_UPDATE_UNDONE:
      return headed("⚠️", camText("{0}: node update undone", {who}),
                    camText("The new firmware did not start or could not reach the hub, so the node runs its old firmware and is not offered "
                            "that update again."));
    case CAM_EVENT_NODE_ALERTS_LOST:
      return headed("⚠️", camText("{0}: node lost alerts", {who}),
                    camText("It lost power holding alerts the hub never got, so something it saw was not recorded. Check its battery and "
                            "wiring."));
    case CAM_EVENT_JAMMING:
      return headed("🚨", camText("Possible jamming"),
                    camText("{0} nodes stopped reporting at the same time. Batteries fail one at a time, so something may be blocking the "
                            "radio, such as a jammer.",
                            {std::to_string(leadingNumber(detail))}));
    case CAM_EVENT_BUSY_SENSOR:
      return headed(
          "⚠️", camText("{0} fires often", {who}),
          camText("{0} times within an hour. Every alert still goes to the NVR; check its aim and wiring.", {std::to_string(CAM_BUSY_ALERTS)}));
    case CAM_EVENT_TIME_REFUSED: {
      char* end = nullptr;
      long long step = strtoll(detail.c_str(), &end, 10);  // "+10800 s"
      if (end == detail.c_str()) step = 0;                 // no number: said as no time, never a wrong one
      std::string by = camDurationText((uint32_t)(step < 0 ? -step : step));
      return headed("⚠️", camText("Clock change refused"),
                    (step < 0 ? camText("An NTP reading would have put the clock back by {0}.", {by})
                              : camText("An NTP reading would have put the clock forward by {0}.", {by})) +
                        " " + camText("Someone may be faking the time; if the clock is wrong, save the Time page to take the next reading."));
    }
    case CAM_EVENT_WAITING_CLEARED:
      return headed("🗑️", camText("Waiting alerts cleared"),
                    camText("{0} alerts waiting for the NVR were cleared on the web page, so it will not record them.",
                            {std::to_string(leadingNumber(detail))}));
    case CAM_EVENT_BACKUP_NETWORK:
      return delayed  // here: not the backup but the main network again
                 ? headed("✅", camText("The hub is back on its main Wi-Fi"), detail)
                 : headed("📡", camText("The hub is on its backup Wi-Fi"),
                          camText("{0}, as the main one is not answering. The NVR gets alerts only if it is on that network too.", {detail}));
    case CAM_EVENT_NETWORKS_SWAPPED:
      return headed("📡", camText("Wi-Fi networks swapped"), camText("{0} is now the main network, as the NVR is on it.", {detail}));
    default: return camText("{0}: {1}", {who, camText(camEventName(kind, true, delayed))});
  }
}

static const char* modeText(const std::string& mode) {
  return camText(mode == "disarmed" ? "disarmed" : mode == "home" ? "armed home" : "armed away");
}

// The last test alert, and a word to send one when it is over a month old, or none is known.
static std::string testText(long long agoS, bool remind) {
  if (agoS < 0)
    return remind ? camText("No test alert in the last month: send one from the hub's Overview, to see that the NVR still records.")
                  : camText("No test alert this week.");
  if (remind && agoS > CAM_TEST_REMIND_AFTER_S)
    return camText("Last test alert {0} ago, over a month: send one from the hub's Overview, to see that the NVR still records.",
                   {camDurationText((uint32_t)agoS)});
  return camText("Last test alert {0} ago.", {camDurationText((uint32_t)agoS)});
}

// "• Gate: silent", a line each.
static std::string bullets(const std::vector<std::string>& items) {
  std::string out;
  for (const std::string& i : items) out += "\n• " + i;
  return out;
}

static std::string capital(const char* text) {
  std::string s(text);
  if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = (char)(s[0] - 'a' + 'A');
  return s;
}

// "Armed away · the NVR is listening"
static std::string stateLine(const std::string& mode, bool nvrListening) {
  return capital(modeText(mode)) + " · " + camText(nvrListening ? "the NVR is listening" : "the NVR is NOT listening");
}

static std::string alertsLine(int alerts, int notDelivered, bool allCounted, bool week) {
  std::string n = std::to_string(alerts);
  std::string m = week ? (allCounted ? camText("Alerts: {0} in the last 7 days", {n}) : camText("Alerts: at least {0} in the last 7 days", {n}))
                       : (allCounted ? camText("Alerts: {0} in the last day", {n}) : camText("Alerts: at least {0} in the last day", {n}));
  if (notDelivered)
    m += ", " + camText("{0} not delivered to the NVR", {std::to_string(notDelivered)});
  else if (alerts)
    m += std::string(", ") + camText("all delivered to the NVR");
  return m;
}

std::string camCheckResultText(const std::string& why) {
  const char answered[] = "the service answered ";  // with its status, as cam_checkin.cpp words it
  if (why.compare(0, sizeof(answered) - 1, answered) == 0) return camText("the service answered {0}", {why.substr(sizeof(answered) - 1)});
  return camText(why.c_str());
}

std::string camDailyMessage(const CamDailyCheck& d) {
  std::string m = "📋 " + camText("Daily check, {0}", {d.hub});
  m += "\n" + camText("Nodes: {0} of {1} heard in the last day", {std::to_string(d.heard), std::to_string(d.nodes)});
  m += "\n" + alertsLine(d.alerts, d.notDelivered, d.allCounted, false);
  m += "\n" + stateLine(d.mode, d.nvrListening);
  m += "\n" + testText(d.testAgoS, true);
  m += "\n\n" + (d.problems.empty() ? std::string(camText("No problems with the sensors.")) : camText("Problems:") + bullets(d.problems));
  if (!d.photosFailed.empty()) m += "\n\n📷 " + std::string(camText("Photos that could not be taken:")) + bullets(d.photosFailed);
  // Told only when low, as a figure every day would be read past; the JSON has it every day.
  if (d.memoryLow && d.memoryLow < CAM_MEMORY_LOW_WARN)
    m += "\n⚠️ " + camText("Free memory fell to {0} KB, which risks dropped work: see Device info.", {std::to_string(d.memoryLow / 1024)});
  if (!d.backupNetwork.empty()) m += "\n📡 " + camText("On its backup Wi-Fi network, {0}, as its main one is not answering.", {d.backupNetwork});
  // Every day while it stays so, as the least since the start cannot come back up; a stack overflow restarts the hub.
  if (d.stackLeast && d.stackLeast < CAM_STACK_LOW_WARN)
    m += "\n⚠️ " + camText("The main loop's stack came within {0} bytes of running out, which would restart the hub: see Device info.",
                          {std::to_string(d.stackLeast)});
  // Told only when failing: the service itself tells you if the calls stop, so a working one needs no line.
  if (!d.muted.empty()) {
    m += "\n🔕 " + std::string(camText("Messages muted, though the NVR records them:"));
    for (const std::string& x : d.muted) m += "\n• " + x;
  }
  if (!d.outsideFailing.empty()) m += "\n⚠️ " + camText("The outside check is not getting through: {0}.", {camCheckResultText(d.outsideFailing)});
  if (!d.nvr.empty()) m += "\n\n" + d.nvr;
  return m;
}

std::string camWeeklyMessage(const CamWeeklySummary& w) {
  std::string m = "📊 " + camText("Weekly summary, {0}", {w.hub});
  m += "\n" + alertsLine(w.alerts, w.notDelivered, w.allCounted, true);
  if (w.busiestAlerts) m += "\n" + camText("Most from {0} ({1})", {w.busiest, std::to_string(w.busiestAlerts)});
  if (w.held) m += "\n" + camText("{0} more only logged, while disarmed, armed home or in quiet hours", {std::to_string(w.held)});
  m += "\n" + camCount(w.problems, "{0} problem reported", "{0} problems reported");
  m += "\n" + stateLine(w.mode, w.nvrListening);
  m += "\n" + testText(w.testAgoS, false);
  if (!w.batteries.empty()) m += "\n\n" + std::string(camText("Batteries running low:")) + bullets(w.batteries);
  m += "\n\n" +
       (w.nowProblems.empty() ? std::string(camText("No problems with the sensors now.")) : camText("Problems now:") + bullets(w.nowProblems));
  if (!w.nvr.empty()) m += "\n\n" + w.nvr;
  return m;
}

std::string camDurationText(uint32_t seconds) {
  uint32_t m = (seconds + 59) / 60;
  if (m < 60) return camText("{0} min", {std::to_string(m)});
  if (m < 48 * 60) return camText("{0} h {1} min", {std::to_string(m / 60), std::to_string(m % 60)});
  return camText("{0} days {1} h", {std::to_string(m / 1440), std::to_string(m / 60 % 24)});
}

// ---- one record ----

static void put32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static uint32_t get32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

static uint32_t checksum(const uint8_t* p, size_t n) {  // FNV-1a
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
  return h;
}

// 0 version, 1 kind, 2 flags (1 active, 2 delayed), 3 battery, 4 received (8), 12 age, 16 offS, 20 target count,
// 21 three targets of distance (2) and direction (1), 30 sensor (22), 52 text (26), 78 zeros, 92 checksum of bytes 0-91.
std::string camStartDetail(const std::string& reason, const std::string& version) {
  std::string both = reason + START_NOW + version;
  return both.size() < sizeof(CamEvent::text) ? both : "now " + version;
}

void camEventEncode(const CamEvent& e, uint8_t out[CAM_EVENT_RECORD]) {
  memset(out, 0, CAM_EVENT_RECORD);
  out[0] = RECORD_VERSION;
  out[1] = e.kind;
  out[2] = (uint8_t)((e.active ? 1 : 0) | (e.delayed ? 2 : 0));
  out[3] = e.battery;
  uint64_t received = (uint64_t)(int64_t)e.received;
  put32(out + 4, (uint32_t)received);
  put32(out + 8, (uint32_t)(received >> 32));
  put32(out + 12, e.age);
  put32(out + 16, e.offS);
  out[20] = e.targetCount;
  for (int i = 0; i < S2O_MAX_TARGETS; i++) {
    out[21 + 3 * i] = (uint8_t)e.targets[i].distanceCm;
    out[22 + 3 * i] = (uint8_t)(e.targets[i].distanceCm >> 8);
    out[23 + 3 * i] = e.targets[i].direction;
  }
  memcpy(out + 30, e.sensor, sizeof(e.sensor));
  memcpy(out + 52, e.text, sizeof(e.text));
  out[30 + sizeof(e.sensor) - 1] = 0;
  out[52 + sizeof(e.text) - 1] = 0;
  static_assert(52 + sizeof(CamEvent::text) <= 92, "the detail runs into the checksum");
  put32(out + 92, checksum(out, 92));
}

bool camEventDecode(const uint8_t in[CAM_EVENT_RECORD], CamEvent& out) {
  if (in[0] != RECORD_VERSION || get32(in + 92) != checksum(in, 92) || in[20] > S2O_MAX_TARGETS) return false;
  CamEvent e;
  e.kind = in[1];
  e.active = in[2] & 1;
  e.delayed = (in[2] & 2) != 0;
  e.battery = in[3];
  e.received = (time_t)(int64_t)((uint64_t)get32(in + 4) | ((uint64_t)get32(in + 8) << 32));
  e.age = get32(in + 12);
  e.offS = get32(in + 16);
  e.targetCount = in[20];
  for (int i = 0; i < S2O_MAX_TARGETS; i++) {
    e.targets[i].distanceCm = (uint16_t)(in[21 + 3 * i] | (in[22 + 3 * i] << 8));
    e.targets[i].direction = in[23 + 3 * i];
  }
  memcpy(e.sensor, in + 30, sizeof(e.sensor));
  memcpy(e.text, in + 52, sizeof(e.text));
  e.sensor[sizeof(e.sensor) - 1] = 0;
  e.text[sizeof(e.text) - 1] = 0;
  out = e;
  return true;
}

// Quoted when it holds a comma, quote or line break; a leading = + - @, tab or CR is defused against formula injection.
static std::string csvText(const std::string& s) {
  std::string out = !s.empty() && s[0] && strchr("=+-@\t\r", s[0]) ? "'" + s : s;
  if (out.find_first_of(",\"\r\n") == std::string::npos) return out;
  std::string quoted = "\"";
  for (char ch : out) {
    if (ch == '"') quoted += '"';
    quoted += ch;
  }
  return quoted + "\"";
}

// camDurationText in English: the history's columns stay English whatever language the messages are in.
static std::string englishDuration(uint32_t seconds) {
  uint32_t m = (seconds + 59) / 60;
  if (m < 60) return std::to_string(m) + " min";
  if (m < 48 * 60) return std::to_string(m / 60) + " h " + std::to_string(m % 60) + " min";
  return std::to_string(m / 1440) + " days " + std::to_string(m / 60 % 24) + " h";
}

std::string camEventCsvLine(const CamEvent& e) {
  static const char* const DIRECTIONS[] = {"", "approaching", "moving away", "left to right", "right to left"};
  bool clockOk = e.received >= CAM_CLOCK_VALID_AFTER, ageKnown = e.age != S2O_AGE_UNKNOWN;
  std::string what = camEventName(e.kind, e.active, e.delayed);
  if (e.offS != S2O_AGE_UNKNOWN && (e.kind == CAM_EVENT_HUB_STARTED || e.kind == CAM_EVENT_NETWORK_LOST))
    what += " for up to " + englishDuration(e.offS);
  int nearest = -1;
  for (int i = 0; i < e.targetCount; i++)
    if (nearest < 0 || e.targets[i].distanceCm < e.targets[nearest].distanceCm) nearest = i;
  std::string distance, direction;
  if (nearest >= 0) {
    const S2oTarget& t = e.targets[nearest];
    char metres[16];
    snprintf(metres, sizeof(metres), "%.2f", t.distanceCm / 100.0);
    if (t.distanceCm != S2O_DISTANCE_UNKNOWN) distance = metres;
    if (t.direction < CAM_DIRECTIONS) direction = DIRECTIONS[t.direction];
  }
  return (clockOk ? iso(e.received) : std::string()) + "," + (clockOk && ageKnown ? iso(e.received - (time_t)e.age) : std::string()) + "," +
         e.sensor + "," + csvText(e.text) + "," + what + "," + (e.battery == S2O_BATTERY_UNKNOWN ? std::string() : std::to_string(e.battery)) + "," +
         distance + "," + direction + "\n";
}

// ---- the log ----

void CamEventLog::remember(const CamEvent& e) {
  ring_[next_] = e;
  next_ = (next_ + 1) % RECENT;
  if (count_ < RECENT) count_++;
  added_++;
}

void CamEventLog::load() {
  size_t oldSize = storage_.fileSize(LOG_OLD), curSize = storage_.fileSize(LOG);
  oldBytes_ = oldSize - oldSize % CAM_EVENT_RECORD;  // a record cut short at the end is written over by the next one
  curBytes_ = curSize - curSize % CAM_EVENT_RECORD;
  // Only the newest are read, for the Events page. The rest stays on storage until someone downloads it.
  oldRecords_ = oldBytes_ / CAM_EVENT_RECORD;
  allRecords_ = oldRecords_ + curBytes_ / CAM_EVENT_RECORD;
  chunk_.clear();
  for (size_t i = allRecords_ > (size_t)RECENT ? allRecords_ - RECENT : 0; i < allRecords_; i++) {
    CamEvent e;
    if (recordAt(i, e)) remember(e);
  }
  std::string().swap(chunk_);
  pending_.reserve(PENDING_KEPT);
}

size_t camLogFileMax(size_t total, size_t keep) {
  const size_t least = 64 * CAM_EVENT_RECORD;
  size_t room = total > keep ? (total - keep) / 4 : 0;
  if (room >= CamEventLog::FILE_MAX) return CamEventLog::FILE_MAX;  // as always on a large board
  room -= room % CAM_EVENT_RECORD;
  return room > least ? room : least;
}

// Never throws, as part of raising an alert. While storage refuses, waiting records grow; when they cannot, the oldest goes.
void CamEventLog::add(const CamEvent& e) {
  uint8_t r[CAM_EVENT_RECORD];
  camEventEncode(e, r);
  if (pending_.size() >= PENDING_MAX) pending_.erase(0, CAM_EVENT_RECORD);
  if (pending_.size() + CAM_EVENT_RECORD > pending_.capacity()) {
    size_t more = pending_.capacity() * 2 < PENDING_MAX ? pending_.capacity() * 2 : PENDING_MAX;
    try {
      pending_.reserve(more > pending_.size() + CAM_EVENT_RECORD ? more : pending_.size() + CAM_EVENT_RECORD);
    } catch (const std::bad_alloc&) {
      if (!pending_.empty()) pending_.erase(0, CAM_EVENT_RECORD);
    }
  }
  // First, so an event shown is one that will be saved; only without even the room kept at the start is it not.
  if (pending_.size() + CAM_EVENT_RECORD <= pending_.capacity()) pending_.append((const char*)r, sizeof(r));
  remember(e);
}

bool CamEventLog::clear() {
  bool ok = true;
  for (const char* name : {LOG_OLD, LOG})
    if (storage_.exists(name)) ok = storage_.removeTree(name) && ok;
  count_ = next_ = 0;
  pending_.clear();
  oldBytes_ = curBytes_ = 0;
  oldRecords_ = allRecords_ = 0;
  rotations_ += 2;  // each log a scan was reading is gone
  saveFailed_ = false;
  return ok;
}

bool CamEventLog::save(bool downloading) {
  if (pending_.empty()) return true;
  if (!downloading && curBytes_ + pending_.size() > fileMax_ && storage_.renameFile(LOG, LOG_OLD)) {
    oldBytes_ = curBytes_;
    curBytes_ = 0;
    rotations_++;
  }
  saveFailed_ = !storage_.writeAt(LOG, curBytes_, pending_.data(), pending_.size());
  // Refused, as by full storage: the older log goes for room (not during a download, which reads both).
  if (saveFailed_ && !downloading && curBytes_ && storage_.renameFile(LOG, LOG_OLD)) {
    oldBytes_ = curBytes_;
    curBytes_ = 0;
    rotations_++;
    saveFailed_ = !storage_.writeAt(LOG, 0, pending_.data(), pending_.size());
  }
  if (saveFailed_) return false;
  curBytes_ += pending_.size();
  pending_.clear();
  if (pending_.capacity() > PENDING_KEPT) {  // grown while storage refused: given back, keeping the usual room
    std::string().swap(pending_);
    pending_.reserve(PENDING_KEPT);
  }
  return true;
}

void CamEventLog::scanBegin(CamHistoryScan& s, time_t since, size_t most) const {
  s = CamHistoryScan();
  s.since = since;
  s.most = most;
}

bool CamEventLog::scanStep(CamHistoryScan& s, size_t records, const std::function<void(const CamEvent&)>& each) const {
  CamEvent e;
  // 1 when an event older than since was found or most was reached, 0 to go on.
  auto take = [&](const uint8_t* record) {
    if (!camEventDecode(record, e) || e.received < CAM_CLOCK_VALID_AFTER) return 0;
    if (e.received < s.since) {
      s.complete = true;
      return 1;
    }
    each(e);
    return ++s.seen >= s.most ? 1 : 0;
  };
  auto over = [&]() {
    s.part = 3;
    return true;
  };
  if (s.part == 0) {  // those waiting, all at once, as they are in memory; and the current log as it is at this moment
    for (size_t end = pending_.size() - pending_.size() % CAM_EVENT_RECORD; end >= CAM_EVENT_RECORD; end -= CAM_EVENT_RECORD)
      if (take((const uint8_t*)pending_.data() + end - CAM_EVENT_RECORD)) return over();
    s.part = 1;
    s.left = curBytes_ / CAM_EVENT_RECORD;
    s.rotations = rotations_;
    return false;
  }
  if (s.part > 2) return true;
  if (rotations_ != s.rotations) {                                   // a new log was begun: the current one became the older one
    if (s.part == 2 || rotations_ - s.rotations > 1) return over();  // and the older one, being read, is gone
    s.part = 2;
    s.rotations = rotations_;
  }
  uint8_t chunk[8 * CAM_EVENT_RECORD];
  while (records && s.left) {
    size_t n = s.left < 8 ? s.left : 8;
    n = n < records ? n : records;
    s.left -= n;
    records -= n;
    if (!storage_.readAt(s.part == 2 ? LOG_OLD : LOG, s.left * CAM_EVENT_RECORD, (char*)chunk, n * CAM_EVENT_RECORD)) return over();
    for (size_t i = n; i-- > 0;)
      if (take(chunk + i * CAM_EVENT_RECORD)) return over();
  }
  if (s.left) return false;
  if (s.part == 2) return over();  // the history ends here
  s.part = 2;
  s.left = oldBytes_ / CAM_EVENT_RECORD;
  return false;
}

void CamEventLog::csvBegin(const std::string& sensor, time_t since) {
  oldRecords_ = oldBytes_ / CAM_EVENT_RECORD;
  allRecords_ = oldRecords_ + curBytes_ / CAM_EVENT_RECORD;
  csvSensor_ = sensor;
  csvSince_ = since;
  chunk_.clear();
  // Records are in order received; an undated one counts as late, so halving never skips a wanted one.
  size_t lo = 0, hi = allRecords_;
  while (since && lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    CamEvent e;
    if (recordAt(mid, e) && e.received >= CAM_CLOCK_VALID_AFTER && e.received < since)
      lo = mid + 1;
    else
      hi = mid;
  }
  firstRecord_ = lo;
  lineStart_ = 0;
  lineIndex_ = firstRecord_;
  line_.clear();
  chunk_.clear();
  hasMark_ = false;
}

bool CamEventLog::recordAt(size_t index, CamEvent& e) {
  size_t inChunk = chunk_.size() / CAM_EVENT_RECORD;
  if (index < chunkFirst_ || index >= chunkFirst_ + inChunk) {  // read the next few records of that log in one go
    bool old = index < oldRecords_;
    size_t local = old ? index : index - oldRecords_, inFile = old ? oldRecords_ : allRecords_ - oldRecords_;
    size_t n = inFile - local < 16 ? inFile - local : 16;
    chunk_.resize(n * CAM_EVENT_RECORD);
    chunkFirst_ = index;
    if (!n || !storage_.readAt(old ? LOG_OLD : LOG, local * CAM_EVENT_RECORD, &chunk_[0], chunk_.size())) {
      chunk_.clear();
      return false;
    }
  }
  return camEventDecode((const uint8_t*)chunk_.data() + (index - chunkFirst_) * CAM_EVENT_RECORD, e);
}

size_t CamEventLog::csvRead(size_t offset, char* out, size_t len) {
  const size_t head = sizeof(CSV_HEADER) - 1;
  bool marked = false;
  size_t done = 0;
  while (done < len) {
    size_t at = offset + done, n;
    if (at < head) {
      n = len - done < head - at ? len - done : head - at;
      memcpy(out + done, CSV_HEADER + at, n);
    } else {
      size_t g = at - head;
      // A send cut short asks again from part way through the last piece, so each piece notes where it began.
      if (g < lineStart_) {
        if (hasMark_ && g >= markStart_) {
          lineStart_ = markStart_;
          lineIndex_ = markIndex_;
          line_ = markLine_;
        } else {
          lineStart_ = 0;
          lineIndex_ = firstRecord_;
          line_.clear();
        }
      }
      while (g >= lineStart_ + line_.size()) {
        lineStart_ += line_.size();
        line_.clear();
        if (lineIndex_ >= allRecords_) {  // the end of the history; read ahead again should a piece be asked for again
          std::string().swap(chunk_);
          return done;
        }
        CamEvent e;
        if (recordAt(lineIndex_++, e) && (csvSensor_.empty() || e.sensor == csvSensor_) && (!csvSince_ || e.received >= csvSince_))
          line_ = camEventCsvLine(e);
      }
      if (!marked) {
        markStart_ = lineStart_;
        markIndex_ = lineIndex_;
        markLine_ = line_;
        hasMark_ = marked = true;
      }
      n = len - done < lineStart_ + line_.size() - g ? len - done : lineStart_ + line_.size() - g;
      memcpy(out + done, line_.data() + (g - lineStart_), n);
    }
    done += n;
  }
  return done;
}
