#pragma once
#include <stdint.h>
#include <functional>
#include <string>
#include <vector>
#include "cam_frames.h"
#include "cam_timing.h"
#include "s2o_messages.h"

const int CAM_MAX_SENSORS = 32;  // the hub's sensor table
inline uint8_t camBatteryPercent(int value) { return value >= 0 && value <= 100 ? (uint8_t)value : S2O_BATTERY_UNKNOWN; }

// The hub keeps each key as text; the shared library takes it as this.
inline S2oKey camKey(const std::string& key) { return {(const uint8_t*)key.data(), key.size()}; }

// Reports (s2o_messages.h). parseSensorPacket skips the signature; camCheckPacket checks it too, except for one opened
// from a sealed message, which the seal proved.
bool parseSensorPacket(const uint8_t* data, int len, S2oReport& out);
enum CamPacketCheck { CAM_PACKET_INVALID, CAM_PACKET_SIGNED, CAM_PACKET_BAD_SIGNATURE };
CamPacketCheck camCheckPacket(const uint8_t mac[6], const uint8_t* data, int len, const std::string& key, S2oReport& out, bool sealed = false);
// The signature for a message of len bytes, without its own signature. For senders and tests.
std::string camPacketSignature(const uint8_t mac[6], const uint8_t* data, int len, const std::string& key);

// The signed confirmation of an accepted report, so the node stops resending (s2o_messages.h). Its length; no heap.
int camConfirmationInto(const uint8_t sensorMac[6], const S2oReport& r, const S2oForNode& extra, const std::string& key,
                        uint8_t out[S2O_CONFIRMATION_LEN_MAX]);

// Sealed messages (s2o_messages.h). The message inside, unsigned: its length, 0 for one that is not sealed, -1 for one
// that is not genuine. mac is always the node's. No heap.
int camOpenSealed(const uint8_t mac[6], const uint8_t* data, int len, const std::string& key, bool fromHub, uint8_t* out, int outMax);
// The sealed form of inner: its length, at most S2O_SEALED_EXTRA + innerLen + S2O_SIG_LEN.
int camSeal(const uint8_t mac[6], uint32_t number, const uint8_t* inner, int innerLen, const std::string& key, bool fromHub, uint8_t* out);

// A node fetches a firmware update from the hub in parts; see s2o_messages.h.
struct CamFirmwareAsk {
  uint32_t image = 0, offset = 0;
  uint16_t partMax = S2O_PART_MAX;  // the most the node takes in a part
};
CamPacketCheck camCheckFirmwareAsk(const uint8_t mac[6], const uint8_t* data, int len, const std::string& key, CamFirmwareAsk& out);

const uint32_t CAM_PILOT_S = 86400;  // a day
// A node firmware file on the hub: an ESP32 app image, its chip in the header and its version after S2O_NODE_IMAGE_MARK.
// Its number is the FNV-1a hash of the whole file, never 0.
struct CamNodeImage {
  uint16_t chip = 0;
  std::string version;
  uint32_t number = 0, size = 0;
  // Tried on the pilot node's folder first, offered to the others once it has run it for CAM_PILOT_S, so a bad update
  // cannot take every node out at once. Empty: every node at once.
  std::string pilot;
  uint32_t pilotRan = 0;  // when the hub first heard the pilot run it; 0 not yet
  bool passed(uint32_t now) const { return pilot.empty() || (pilotRan && now >= pilotRan + CAM_PILOT_S); }
};
const uint32_t CAM_MAX_NODE_IMAGE = 3 * 1024 * 1024;
// read(offset, out, len) reads exactly len bytes of the file. False for a file that is not a node's firmware.
bool camCheckNodeImage(const std::function<bool(size_t, char*, size_t)>& read, size_t size, CamNodeImage& out);
std::string camChipName(uint16_t chip);  // "ESP32-C6", or a number for one this hub does not name

// Calls line for each non-empty "key=value" line (CR dropped; value empty without "="). False as soon as line returns false.
bool camKeyLines(const std::string& text, const std::function<bool(const std::string& key, const std::string& value)>& line);

// sensor.txt in the sensor's folder: "hold=SECONDS", "quiet=FROM-TO" (minutes after local midnight), "zone=interior",
// "camera=NAME", "stream=sub". In quiet hours, and for an interior sensor while armed home, an alert is logged but not sent to the NVR.
struct CamSensorSettings {
  uint32_t holdS = 0;  // how long an alert stays active; 0 uses the hub's default
  int quietFrom = -1;  // -1 for no quiet hours
  int quietTo = -1;
  bool interior = false;   // otherwise perimeter, which is watched in every armed mode
  std::string camera;      // the NVR camera to look at for this sensor's alerts, as "camera=" text; empty for none
  bool subStream = false;  // its photo from the camera's sub-stream, smaller, rather than its main stream
};
const uint32_t CAM_MAX_HOLD_S = 3600;
const size_t CAM_MAX_CAMERA = 32;                                              // bytes of the camera's name
bool camValidCamera(const std::string& s);                                     // 1 to 32 bytes, with no control characters
bool camParseSensorSettings(const std::string& text, CamSensorSettings& out);  // false for anything the page would refuse
std::string camSensorSettingsText(const CamSensorSettings& s);
bool camQuiet(const CamSensorSettings& s, int localMinute);  // localMinute -1, an unknown clock, is never quiet

// node.txt in the node's folder: "late=", "silent=", "every=", "repeat=" (seconds) and
// "hw=NUMBER,SENSOR,SENSORPIN,TAMPERPIN,BATTERYPIN,CELL" (255 for no pin). An alert older than late is a past event with
// its own NVR record; a node unheard for silent is reported silent. every and repeat go to the node with each
// confirmation: its report interval when idle and while a sensor stays on.
enum : uint8_t { CAM_LONG_RANGE_OFF, CAM_LONG_RANGE_ALWAYS, CAM_LONG_RANGE_AUTO };
struct CamNodeSettings {
  uint32_t lateS = 0;    // 0 uses the hub's default
  uint32_t silentS = 0;  // 0 uses the hub's default, 3 hours
  uint32_t everyS = 0;   // 0 leaves it to the node
  uint32_t repeatS = 0;  // the same
  bool hwSet = false;    // hardware settings made on the hub
  // Its built-in hardware, never set on the hub, confirmed as what is wired: by its sensor firing on it, or by the page's
  // Keep this. "hwok=1" in node.txt. The hub then stops asking for the hardware to be chosen.
  bool hwOk = false;
  S2oHardware hw;
  // ESP-NOW Long Range for a distant node: off, always, or auto (the node switches while the usual mode struggles).
  uint8_t longRange = CAM_LONG_RANGE_OFF;
};
const uint32_t CAM_MAX_LATE_S = 86400;
const uint32_t CAM_MIN_EVERY_S = 60, CAM_MAX_EVERY_S = 86400;
const uint32_t CAM_MAX_REPEAT_S = 60;
const uint32_t CAM_MIN_SILENT_S = 60, CAM_MAX_SILENT_S = 7 * 86400;
bool camParseNodeSettings(const std::string& text, CamNodeSettings& out);  // false for anything the page would refuse
std::string camNodeSettingsText(const CamNodeSettings& s);

// What a node says about itself (S2O_INFO, s2o_messages.h), sent with its regular reports and kept in its node.txt.
enum CamNodeRestart {
  CAM_RESTART_UNKNOWN,
  CAM_RESTART_POWER,
  CAM_RESTART_BUTTON,
  CAM_RESTART_SOFTWARE,
  CAM_RESTART_CRASH,
  CAM_RESTART_WATCHDOG,
  CAM_RESTART_BROWNOUT,
  CAM_RESTART_KINDS
};
const char* camRestartName(uint8_t reason);  // "brownout", for the page and the log
inline bool camRestartIsFault(uint8_t reason) {
  return reason == CAM_RESTART_CRASH || reason == CAM_RESTART_WATCHDOG || reason == CAM_RESTART_BROWNOUT;
}
struct CamNodeInfo {
  uint32_t everyS = 0;
  bool saving = false;
  uint8_t restart = CAM_RESTART_UNKNOWN;
  uint16_t restarts = 0;
  uint16_t responseMs = S2O_RESPONSE_UNKNOWN;  // not kept in node.txt, as it changes with every alert
  uint16_t chip = S2O_CHIP_UNKNOWN;
  uint32_t refused = 0;
  std::string sensor, version;
  bool hasHardware = false;  // what the node says it runs
  S2oHardware hardware;
  bool hasFresh = false;  // the hub's number, in this message only; not kept
  uint32_t fresh = 0;
  bool sendsFresh = false;  // kept: once a node has sent the number, info without it is a recording
  uint8_t sends = 0;        // how many sends its last alert took, 0 unknown; not kept, as it changes with every alert
  bool hasExtras = false;   // it said sends and lost; not kept
  uint16_t lost = 0;        // alerts it held unconfirmed when it lost power, since it was set up; kept
  bool longRange = false;   // it sends in ESP-NOW's Long Range mode, as asked; kept
  bool takesMore = false;   // from v0.6.0 on: a second sensor, the confirmation's second byte of flags; kept
  bool takesSolar = false;  // it says its battery's voltage and charging, and takes the solar pins; kept
  // Not kept, as they change with every info: its battery's and panel's millivolts (0 unknown), and its charging.
  uint16_t millivolts = 0, panelMillivolts = 0;
  uint8_t charge = S2O_CHARGE_UNKNOWN;
  // Everything node.txt keeps of it.
  bool operator==(const CamNodeInfo& o) const {
    return everyS == o.everyS && saving == o.saving && restart == o.restart && restarts == o.restarts && chip == o.chip && refused == o.refused &&
           sensor == o.sensor && version == o.version && hasHardware == o.hasHardware && (!hasHardware || hardware == o.hardware) &&
           sendsFresh == o.sendsFresh && lost == o.lost && longRange == o.longRange && takesMore == o.takesMore && takesSolar == o.takesSolar;
  }
};
CamPacketCheck camCheckNodeInfo(const uint8_t mac[6], const uint8_t* data, int len, const std::string& key, CamNodeInfo& out,
                                bool sealed = false);  // as camCheckPacket
bool camParseNodeInfo(const std::string& text, CamNodeInfo& out);
std::string camNodeInfoText(const CamNodeInfo& info);
// Hardware settings as "NUMBER,SENSOR,SENSORPIN,TAMPERPIN,BATTERYPIN,CELL", 255 for no pin, then ",SENSOR2,SENSOR2PIN"
// with a second sensor or solar pins, then ",CHARGEPIN,FULLPIN,PANELPIN" with solar pins.
std::string camHardwareText(const S2oHardware& hw);
// A node asking for its hardware settings (S2O_HARDWARE_ASK), and the hub's answer, signed with the node's key.
CamPacketCheck camCheckHardwareAsk(const uint8_t mac[6], const uint8_t* data, int len, const std::string& key);
// Its length; more: with the second sensor, for a node that takes it; solar: with the solar pins, likewise.
int camHardwareMessage(const uint8_t mac[6], const S2oHardware& hw, const std::string& key, uint8_t out[S2O_HARDWARE_LEN_SOLAR], bool more,
                       bool solar = false);
bool camParseHardware(const std::string& text, S2oHardware& out);
// Silent time from the report interval: a quarter longer, at least 10 minutes longer; 0 when unknown. A node's own
// setting comes first.
uint32_t camAutoSilentS(uint32_t everyS);

// Overdue: a regular report a fifth of its interval plus a minute late. Sooner than silent; only for jamming.
uint32_t camOverdueMs(uint32_t everyS);

// Several steady nodes going quiet together point to a jammer, as batteries run out one at a time. Two or more becoming
// overdue within CAM_JAM_WINDOW_MS are reported once, until none is overdue that recently.
class CamJamWatch {
 public:
  // Returns how many nodes went quiet together when that is to be reported now, else 0. together(n) then says which.
  int update(const bool overdue[], int count, uint32_t now);
  bool together(int n) const { return on_[n] && now_ - at_[n] < CAM_JAM_WINDOW_MS; }

 private:
  bool on_[CAM_MAX_SENSORS] = {false};
  uint32_t at_[CAM_MAX_SENSORS] = {0};
  uint32_t now_ = 0;
  bool reported_ = false;
};

// A sensor firing many times an hour is likely faulty or badly aimed. Counted over an hour from its first alert; reported
// once, and again only after an hour with under a quarter as many. Alerts still go through.
struct CamBusyCount {
  bool started = false, reported = false;
  uint32_t from = 0;
  int count = 0;
  bool note(uint32_t now, int limit);  // one new alert; true when it should be reported now
};

// A node's battery readings, a few a day, in its battery.txt as "SECONDS PERCENT" lines (UTC), to forecast its life.
struct CamBatteryPoint {
  int64_t t = 0;
  uint8_t percent = 0;
};
const int CAM_BATTERY_POINTS = 90;
const int64_t CAM_BATTERY_POINT_EVERY_S = 6 * 3600;
bool camParseBatteryLog(const std::string& text, std::vector<CamBatteryPoint>& out);
std::string camBatteryLogText(const std::vector<CamBatteryPoint>& points);
// Adds a reading when the last is CAM_BATTERY_POINT_EVERY_S old; a rise of 10 points (a new battery) drops the earlier
// ones. True when the log changed.
bool camAddBatteryPoint(std::vector<CamBatteryPoint>& points, int64_t t, uint8_t percent);
// Days left, from a line through the last 30 days: -1 with fewer than 4 readings, under 3 days, or a fall under 3 points.
int camBatteryDaysLeft(const std::vector<CamBatteryPoint>& points);

// A node's hourly signal, a week of it, in its signal.txt as "SECONDS AVERAGE WEAKEST" lines (hour start UTC, dBm).
struct CamSignalPoint {
  int64_t t = 0;
  int8_t average = 0, weakest = 0;
};
const int CAM_SIGNAL_POINTS = 7 * 24;
const int64_t CAM_SIGNAL_HOUR_S = 3600;
bool camParseSignalLog(const std::string& text, std::vector<CamSignalPoint>& out);
std::string camSignalLogText(const std::vector<CamSignalPoint>& points);
// Adds an hour, dropping those over a week old or beyond CAM_SIGNAL_POINTS. One not after the last restarts the log.
void camAddSignalPoint(std::vector<CamSignalPoint>& points, const CamSignalPoint& p);
// The median hourly average of the hours before the newest, from at least a day of them; 0 before that.
int camSignalUsual(const std::vector<CamSignalPoint>& points);
const int CAM_SIGNAL_DROP_DB = 12, CAM_SIGNAL_BACK_DB = 6, CAM_SIGNAL_DROP_HOURS = 2;

// Direction of the nearest target, which is the one shown in the picture.
uint8_t reportDirection(const S2oReport& r);

// Sensor state. Ids are 1-based slots in the hub's sensor table.
class SensorBoard {
 public:
  SensorBoard(int count, uint32_t holdMs) : holdMs_(holdMs), sensors_(count) {}

  // Starts or extends the hold, for holdMs or else the default. Returns false for an unknown id.
  // several: a past-event record standing for more than one sensor, shown with the built-in past-event picture.
  bool trigger(int id, uint32_t now, uint8_t direction = 0, bool delayed = false, uint32_t holdMs = 0, bool several = false);
  bool clear(int id);
  void tick(uint32_t now);  // ends holds that have run out
  bool active(int id) const;
  bool anyActive() const;
  int count() const { return (int)sensors_.size(); }

  // The active sensor to show, cycling when several are active. False when none is.
  bool shown(uint32_t now, int& id, uint8_t& direction, bool& delayed) const;
  bool several(int id) const;
  bool pastEvent(int id) const;  // active, as a past event

 private:
  struct Entry {
    bool on = false;
    bool delayed = false;
    bool several = false;
    uint8_t direction = 0;
    uint32_t until = 0;
  };
  uint32_t holdMs_;
  std::vector<Entry> sensors_;
};

// Past events waiting for their own NVR records, oldest first. By MAC and input, as a deleted sensor's slot can be reused.
struct CamDelayed {
  uint8_t mac[6] = {0, 0, 0, 0, 0, 0};
  uint8_t input = 0;
  uint8_t direction = 0;
  bool several = false;     // other sensors' alerts have joined it, because the queue was full
  bool replay = false;      // only alerts the NVR already missed once, which were logged and sent then
  bool timeKnown = false;   // the report gave its age, so when it happened is known
  uint32_t happenedAt = 0;  // on the millis() clock; the latest of the alerts merged into this one
};

class CamDelayedQueue {
 public:
  static const int SIZE = 16;
  // Joins a waiting alert from the same sensor within holdMs, as live. When full, joins one from that sensor or else the
  // newest, which then stands for several. Every alert gets a record and the count never passes SIZE.
  void add(const uint8_t mac[6], uint8_t input, uint8_t direction, bool timeKnown, uint32_t happenedAt, uint32_t holdMs, bool several = false,
           bool replay = false);
  bool take(CamDelayed& out);  // the oldest; false when none is waiting
  int count() const { return count_; }
  const CamDelayed& at(int n) const { return items_[(head_ + n) % SIZE]; }  // n from 0, the oldest, to count() - 1

 private:
  CamDelayed& slot(int n) { return items_[(head_ + n) % SIZE]; }
  CamDelayed items_[SIZE];
  int head_ = 0, count_ = 0;
};

// When a motion notification goes out: on every change, and repeatedly while active, since the NVR ends its event about
// 2 s after a "true".
class MotionSignal {
 public:
  explicit MotionSignal(uint32_t repeatMs) : repeatMs_(repeatMs) {}
  bool update(bool active, uint32_t now);

 private:
  uint32_t repeatMs_;
  bool started_ = false;
  bool last_ = false;
  uint32_t sentAt_ = 0;
};
