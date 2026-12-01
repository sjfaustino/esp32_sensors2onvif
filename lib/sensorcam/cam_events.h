// The event history: one log on storage, added to and never rewritten, which the Events page, the CSV download and the
// restart all read.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include <functional>
#include <string>
#include <vector>
#include "cam_sensors.h"
#include "cam_storage.h"

const time_t CAM_CLOCK_VALID_AFTER = 1577836800;  // 2020-01-01: earlier means the clock has not been set

// What an event is. The numbers are stored in the log and sent as "kind", so they never change.
enum CamEventKind : uint8_t {
  CAM_EVENT_REPORT = 0,  // an alert or a clear report
  CAM_EVENT_SILENT = 1,
  CAM_EVENT_LOW_BATTERY = 2,
  CAM_EVENT_QUIET_ALERT = 3,  // an alert in quiet hours: logged, not sent to the NVR
  CAM_EVENT_WEAK_SIGNAL = 4,
  CAM_EVENT_NOT_DELIVERED = 5,  // an alert the NVR was not listening for
  CAM_EVENT_NVR_GONE = 6,       // the hub's own events from here on
  CAM_EVENT_NVR_BACK = 7,
  CAM_EVENT_HUB_STARTED = 8,
  CAM_EVENT_NETWORK_LOST = 9,     // the hub was off its Wi-Fi network for a while, without restarting
  CAM_EVENT_DISARMED_ALERT = 10,  // an alert while the hub was disarmed: logged, not sent to the NVR
  CAM_EVENT_ARMED = 11,           // hub events; the detail says from where
  CAM_EVENT_DISARMED = 12,
  CAM_EVENT_HOME_ALERT = 13,  // an interior sensor's alert while armed home: logged, not sent to the NVR
  CAM_EVENT_ARMED_HOME = 14,
  CAM_EVENT_TEST_ALERT = 15,           // asked for on the page or in Home Assistant: a real alert, marked as a test
  CAM_EVENT_RESTART_LOOP = 16,         // several unplanned starts within an hour; a hub start's "active" says it was unplanned
  CAM_EVENT_NODE_FAULT = 17,           // a node restarted for a fault: a crash, its watchdog or a brownout
  CAM_EVENT_BATTERY_RUNNING_OUT = 18,  // a node's battery is forecast to run out within a week
  CAM_EVENT_JAMMING = 19,              // a hub event: several nodes stopped reporting together; the detail says how many
  CAM_EVENT_BUSY_SENSOR = 20,          // a sensor fired CAM_BUSY_ALERTS times within an hour
  CAM_EVENT_TIME_REFUSED = 21,         // a hub event: an NTP reading too far from the clock; the detail is the step, as "+3600 s"
  CAM_EVENT_WAITING_CLEARED = 22,      // a hub event: the alerts waiting for the NVR were cleared on the page; the detail is how many
  CAM_EVENT_BACKUP_NETWORK = 23,       // a hub event: active, it joined its backup Wi-Fi network; else back on its main one; the detail names it
  CAM_EVENT_NODE_UPDATED = 24,         // a node runs the firmware the hub offered it now
  CAM_EVENT_NODE_UPDATE_STOPPED = 25,  // a node stopped fetching an update before the end; logged once for each firmware
  CAM_EVENT_NODE_UPDATE_UNDONE = 26,   // a node went back to the firmware it had, as the update did not start or reach the hub
  CAM_EVENT_NODE_ALERTS_LOST = 27,     // a node lost power holding alerts the hub never got; its page says how many
  CAM_EVENT_SIGNAL_DROPPED = 28,       // a node's signal, for hours, is far below its usual over the week before
  CAM_EVENT_NETWORKS_SWAPPED = 29,     // a hub event: the backup Wi-Fi network became the main one, as the NVR is on it; the detail names it
  CAM_EVENT_KIND_COUNT                 // not a kind: one more than the last, so code can go through them all
};
// The one name for each event, used by the history, the CSV file, the web page and the webhook.
const char* camEventName(uint8_t kind, bool active, bool delayed);
// Every name camEventName can give, each once, in the order of the kinds: what Home Assistant is told to expect.
std::vector<const char*> camEventNames();

// The one wording of each event's notification. who is the sensor, as "Gate (AA-BB-CC-DD-EE-01/1)", or for the hub's own
// events the hub's name. detail and offS are those of a hub event.
std::string camEventMessage(uint8_t kind, const std::string& who, const std::string& detail, uint32_t offS, bool delayed);
// The detail of a start on another firmware: "Firmware update: v0.10.3", or only "now v0.10.3" when both are too
// long for an event's detail.
std::string camStartDetail(const std::string& reason, const std::string& version);

// The daily check Notifications can send: one message saying the system works, whose absence says it does not.
struct CamDailyCheck {
  std::string hub;
  std::string mode;                   // "away", "home" or "disarmed"
  int nodes = 0, heard = 0;           // the nodes, and those heard from in the last day
  std::vector<std::string> problems;  // as "Gate: silent"
  int alerts = 0, notDelivered = 0;   // in the last day
  bool allCounted = true;             // false when the events kept in memory do not reach back a whole day
  bool nvrListening = false;
  long long testAgoS = -1;    // since the last test alert; -1 when none is among the events kept in memory
  uint32_t memoryLow = 0;     // the least free memory since the last daily check, in bytes; 0 when not known
  uint32_t stackLeast = 0;    // the least the main loop's stack has had free since the start, in bytes; 0 when not known
  std::string backupNetwork;  // the backup Wi-Fi network the hub is on; empty on the main one
};
std::string camDailyMessage(const CamDailyCheck& d);

// The weekly summary: the past seven days from the history, and how things stand now.
struct CamWeeklySummary {
  std::string hub;
  std::string mode;                  // "away", "home" or "disarmed"
  int alerts = 0, notDelivered = 0;  // alerts sent to the NVR in the week, and those it was not listening for
  int held = 0;                      // alerts only logged: while disarmed, armed home or in quiet hours
  int tests = 0, problems = 0;       // test alerts, and node and hub problems
  bool allCounted = true;            // false when the history kept does not reach back a whole week
  std::string busiest;               // the sensor with the most alerts, by name; empty when there were none
  int busiestAlerts = 0;
  std::vector<std::string> batteries;    // as "Gate: about 12 days", for those forecast to run out within a month
  std::vector<std::string> nowProblems;  // as the daily check's
  bool nvrListening = false;
  long long testAgoS = -1;  // since the last test alert; -1 when there was none in the week
};
std::string camWeeklyMessage(const CamWeeklySummary& w);

// A length of time as people say it: "7 min", "2 h 13 min", "3 days 4 h". Rounded up to the minute.
std::string camDurationText(uint32_t seconds);

struct CamEvent {
  time_t received = 0;
  uint32_t age = 0;      // how long ago it happened, as the sensor said
  char sensor[22] = "";  // AA-BB-CC-DD-EE-FF/255, or "hub" for the hub's own events
  // A sensor event's sensor name, or a hub event's detail, such as why the hub started and the firmware it runs now.
  // Sent as "name" or "detail". 40 bytes, of which a firmware before took 26, reading the rest as unused.
  char text[40] = "";
  uint8_t kind = CAM_EVENT_REPORT;  // a CamEventKind
  bool active = false;
  bool delayed = false;
  uint8_t battery = CAM_BATTERY_UNKNOWN;
  uint8_t targetCount = 0;
  SensorTarget targets[CAM_MAX_TARGETS];
  uint32_t offS = CAM_AGE_UNKNOWN;  // how long the hub was off or off the network, at most, for those events
};

// An event as the older firmware kept it, as a copy of its memory, before the history was a file of records: the layout
// CamEvent had then, its detail 26 bytes. Kept as it was, to read such a copy; CamEvent has changed since.
struct CamLegacyEvent {
  time_t received;
  uint32_t age;
  char sensor[22];
  char text[26];
  uint8_t kind;
  bool active;
  bool delayed;
  uint8_t battery;
  uint8_t targetCount;
  SensorTarget targets[CAM_MAX_TARGETS];
  uint32_t offS;
};

// One event on storage: 96 bytes, little-endian, the same on every machine, with a checksum so a record cut short by a
// power cut is found and skipped.
const size_t CAM_EVENT_RECORD = 96;
void camEventEncode(const CamEvent& e, uint8_t out[CAM_EVENT_RECORD]);
bool camEventDecode(const uint8_t in[CAM_EVENT_RECORD], CamEvent& out);  // false for a damaged record
std::string camEventCsvLine(const CamEvent& e);                          // with its line break
// The size at which the log becomes the older log, for storage of total bytes of which keep must stay free for other
// files: CamEventLog::FILE_MAX, or on small storage, such as a 4 MB board's, a quarter of the rest, so both logs fit in
// it with room for some pictures. Whole records, and never below 64 of them.
size_t camLogFileMax(size_t total, size_t keep);

// A read of the history from a time back, newest first, done a few records at a time, so the hub's loop is never held
// for long. See CamEventLog::scanStep.
struct CamHistoryScan {
  time_t since = 0;
  size_t most = 0, seen = 0;
  int part = 0;            // 0 the events waiting to be saved, 1 the current log, 2 the older one, 3 over
  size_t left = 0;         // records of that part still to read, counting back from where it ended when it began
  uint32_t rotations = 0;  // the log's rotations when that part began: one moves the current log to the older one
  bool complete = false;   // it reached an event older than since, so every one since then was handed out
};

class CamEventLog {
 public:
  static const int RECENT = 64;               // the newest, kept in memory for the Events page
  static const size_t FILE_MAX = 256 * 1024;  // then the log becomes the older log, so about 5400 events are kept

  explicit CamEventLog(const CamStorage& storage) : storage_(storage) {}
  void setFileMax(size_t bytes) { fileMax_ = bytes; }  // see camLogFileMax
  size_t fileMax() const { return fileMax_; }
  // Reads the newest events. Converts the history of firmware from before this log, once.
  void load();
  void add(const CamEvent& e);  // kept in memory until save()
  // Adds what is waiting to the log. Starting a new log is put off while a download reads the old one. When storage
  // refuses, as when it is full, the older log is given up for room and the save tried once more. False when it still
  // refused, in which case the events stay waiting and the next save tries again.
  bool save(bool downloading);
  bool waiting() const { return !pending_.empty(); }
  bool saveFailed() const { return saveFailed_; }
  int count() const { return count_; }
  uint32_t added() const { return added_; }  // events remembered since the start, including those read from storage
  const CamEvent& recent(int n) const { return ring_[(next_ - 1 - n + 2 * RECENT) % RECENT]; }  // 0 is the newest
  size_t bytesOnStorage() const { return oldBytes_ + curBytes_; }

  // The whole history as CSV: after csvBegin, csvRead hands it out piece by piece, in order or repeating a piece, and
  // gives fewer bytes than asked only at the end. Events added meanwhile are left for the next download. With a sensor,
  // only its events; with since, only those received from then on, found by halving, and without the history of older
  // firmware. One download at a time, as there is one place it has got to.
  void csvBegin(const std::string& sensor = std::string(), time_t since = 0);
  // Hands each event received since then to each, newest first: those waiting to be saved, then the logs on storage, a
  // few records at a time. Stops after most of them. True when it reached an older event, so every one since then was
  // handed out; false when the history kept ends first, most was reached or storage could not be read. Events from
  // before the clock was set are skipped, as their time is not known.
  bool eachSince(time_t since, size_t most, const std::function<void(const CamEvent&)>& each) const;
  // The same in steps: scanBegin, then scanStep on each pass, each reading up to records more, until it is over. A new
  // log begun meanwhile moves the current one to the older one under the scan; it follows, and when the older log it was
  // reading is gone it stops there, not complete.
  void scanBegin(CamHistoryScan& s, time_t since, size_t most) const;
  bool scanStep(CamHistoryScan& s, size_t records, const std::function<void(const CamEvent&)>& each) const;
  size_t csvRead(size_t offset, char* out, size_t len);

 private:
  bool recordAt(size_t index, CamEvent& e);  // index over the older log, then the current one
  void remember(const CamEvent& e);
  const CamStorage& storage_;
  size_t fileMax_ = FILE_MAX;
  CamEvent ring_[RECENT];
  int count_ = 0, next_ = 0;
  uint32_t added_ = 0;
  std::string pending_;  // encoded records not yet on storage
  bool saveFailed_ = false;
  uint32_t rotations_ = 0;              // how often the current log became the older one, for a scan under way
  size_t oldBytes_ = 0, curBytes_ = 0;  // whole records in each log; a cut-off record after them is written over
  // The download in progress: a snapshot of the sizes, and where it has got to.
  size_t legacyOld_ = 0, legacyCur_ = 0, oldRecords_ = 0, allRecords_ = 0;
  size_t lineStart_ = 0, lineIndex_ = 0;  // the line being handed out, and the record after it
  std::string line_;
  bool hasMark_ = false;  // where the last piece began, for a piece asked for again
  size_t markStart_ = 0, markIndex_ = 0;
  std::string markLine_;
  std::string chunk_;      // records read ahead from storage
  std::string csvSensor_;  // the download's choice: one sensor, and events from a time on
  time_t csvSince_ = 0;
  size_t firstRecord_ = 0;  // the first record that can be from csvSince_ on
  size_t chunkFirst_ = 0;
};
