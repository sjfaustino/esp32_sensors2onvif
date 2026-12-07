// The alarm: sensors, their reports and health, arming, the history, alerts waiting for an NVR record, and the check that
// each reached the NVR. It decides; SensorCamServer connects it to the network.
#pragma once
#include <stdint.h>
#include <time.h>
#include <functional>
#include <string>
#include <vector>
#include "cam_config.h"
#include "cam_delivery.h"
#include "cam_events.h"
#include "cam_node_images.h"
#include "cam_pairing.h"
#include "cam_sensor_table.h"
#include "cam_sensors.h"
#include "cam_storage.h"
#include "cam_timing.h"

// What the alarm needs from the rest of the hub.
class CamAlarmOutside {
 public:
  virtual ~CamAlarmOutside() = default;
  virtual bool nvrListening(uint32_t now) const = 0;                     // whether an alert started now would reach the NVR
  virtual bool nvrToldSince(uint32_t at) const = 0;                      // whether the NVR has been shown an alert on since at
  virtual bool downloadingHistory() const = 0;                           // the history is being sent, so its files must not be rotated
  virtual void notifyHook(int id, CamEventKind kind, bool delayed) = 0;  // a sensor's event, for the webhook
  virtual void notifyHubHook(CamEventKind kind, const std::string& detail, const std::string& message) = 0;
  virtual void sensorReset(int id) = 0;                 // sensor id is new or gone, so what was shown of it is forgotten
  virtual void sensorsRescanned(bool listChanged) = 0;  // the table was rebuilt; listChanged: a sensor added, deleted or renamed
};

const uint32_t CAM_SEAL_BLOCK = 1u << 20;  // numbers for sealed messages reserved at a time: a flash write per million

class CamAlarm {
 public:
  using Health = CamSensorTable::Health;
  using Node = CamSensorTable::Node;
  using Slot = CamSensorTable::Slot;

  // cfg holds the start-up settings, which never change; what the pages change later is the part's own. It and the parts outlive the alarm.
  CamAlarm(const CamConfig& cfg, CamChip& chip, CamRadio& radio, CamStore& store, CamStorage& storage, CamSensorTable& table,
           const CamNodeImages& images, CamAlarmOutside& outside, CamMemoryFailures& failures, std::function<uint32_t()> millisFn);
  void begin();  // reads the sensor table, the history and the alerts that were waiting
  // The weather where the hub is, for the solar forecast; left unset, it is learnt and told without it.
  void setWeather(const CamWeather* weather) { weather_ = weather; }
  const std::vector<CamWeatherDay>& weatherDays() const;
  // A node's solar forecast now: from its days, the weather and its battery now.
  CamSolarForecast solarForecast(int id) const;
  int32_t localDay(time_t t) const;  // the local day of a time, by the hub's clock; 0 when it is not set
  void tick(uint32_t now);           // alerts, health checks, saving and confirming: once a pass, before serving the network
  void networkUp() { networkSeen_ = true; }
  time_t lastAlive() const { return lastAlive_; }        // the last time the previous run knew it was running; 0 when unknown
  void networkLost(uint32_t seconds);                    // on rejoining Wi-Fi after being off it, without a restart
  void backupNetwork(bool on, const std::string& name);  // joined the backup network, or the main one again: name is that network
  void networksSwapped(const std::string& main);         // the backup became the main network, named, as the NVR is on it
  void timeRefused(int64_t stepS);                       // an NTP reading that would have moved the clock this far was refused
  // Drops and logs the alerts waiting for an NVR record: how many, or -1 while an alert is on.
  int clearWaiting();
  void saveNow();  // writes any events not yet saved; before a restart
  // A report or node info from ESP-NOW, plain or sealed; from the task that calls tick(). sealed: it was opened from a
  // sealed message, and is answered sealed.
  void espNowReport(const uint8_t mac[6], const uint8_t* data, int len, int8_t rssi, bool sealed = false);
  // A report over HTTP: 200 once saved, 404 for no such sensor, 507 when it could not be saved.
  int webReport(const uint8_t mac[6], uint8_t input, const S2oReport& r);

  // ---- arming: cam_alarm_arming.cpp ----
  bool armed() const { return armMode_ != CAM_DISARMED; }
  CamArmMode armMode() const { return armMode_; }
  int64_t disarmedUntil() const { return disarmedUntil_; }  // see camTimedDisarmOver; 0 for a disarm without an end
  // Arms away or home, or disarms for minutes (0 until armed); from is for the history. False when it could not be saved.
  bool setArmMode(CamArmMode mode, const std::string& from, uint32_t minutes = 0);
  // An alert from sensor id that takes the whole path, whatever the arm mode, and is logged as a test. False for no such sensor.
  bool testAlert(int id);
  long long disarmSecondsLeft(uint32_t now) const;   // -1 when not known
  time_t lastTestAt() const { return lastTestAt_; }  // the newest test alert, kept after it leaves the events in memory

  // ---- the sensors, as CamSensorTable holds them. A sensor's id runs from 1, as 0 means none. ----
  void rescan();                   // reads the table again from the folders on storage, and lets go of sensors gone
  bool updateReady(int id) const;  // a firmware update waits for this sensor's node
  // Why a pilot's firmware is held from the others: "gone", "undone", "not-running", "silent" or "not-heard"; or nullptr.
  const char* pilotTrouble(const CamNodeImage& f) const;
  void refuseSignature(int id);              // a message from this sensor's node had the wrong signature
  void noteSignalHour(int id, int8_t rssi);  // a report's signal, for the node's hour in signal.txt
  // A walk test on the node, until that time in seconds since 1970, or 0 to stop it. False for a node without a folder.
  bool setWalkTest(const uint8_t mac[6], uint32_t until);
  // Placing the node, for CAM_PLACE_MS, or no longer: it reports every 2 s, showing its signal. False likewise.
  bool setPlacing(const uint8_t mac[6], bool on);
  // Asks the node to blink at its next report, so someone can find it, or no longer. False likewise.
  bool setFinding(const uint8_t mac[6], bool on);
  // Asks the node to send a test alert at its next report, or no longer. False for a node without a folder.
  bool setNodeTest(const uint8_t mac[6], bool on);
  void setConfirmUnsavedMs(uint32_t ms) { confirmUnsavedMs_ = ms; }  // for the PC tests
  int placingLeftS(const CamSensorTable::Node& node) const;          // seconds of placing left, 0 when not
  int faultsToday(const CamSensorTable::Node& node) const;           // its restarts for a fault in the last day, of the last few
  void updateAsked(int id, uint32_t size);                           // sensor id's node asked for a part of a firmware image this size
  void updateReached(int id, uint32_t offset, uint32_t end);         // and has got this far, and was sent parts up to end

  // ---- settings the pages change while the hub runs ----
  bool healthAlarm() const { return healthAlarm_; }  // a silent node or low battery also raises an NVR alarm
  void setHealthAlarm(bool on) { healthAlarm_ = on; }
  uint32_t rearmMinutes() const { return rearmMinutes_; }  // how long a disarm from Home Assistant lasts; 0 until armed again
  void setRearmMinutes(uint32_t minutes) { rearmMinutes_ = minutes; }

  const SensorBoard& board() const { return sensors_; }  // which alerts are on, for the NVR and the picture
  CamEventLog& log() { return log_; }
  // The event history cleared, then its first event saying so and from where, as "the web page": sent as a hub event
  // is, so clearing it can never go unseen. False when storage would not remove it.
  bool clearHistory(const std::string& from);
  // A note in the history about sensor id, such as its messages muted (CAM_EVENT_MUTED): logged only, sent nowhere.
  void sensorNote(int id, CamEventKind kind);
  const CamEventLog& log() const { return log_; }
  int delayedCount() const { return delayed_.count(); }  // past events waiting their turn
  // Records still owed to the NVR: past events waiting their turn, and alerts it missed, to replay once it listens.
  int waitingCount() const { return delayed_.count() + delivery_.missed().count(); }
  // An alert is on, which a planned restart would cut short. Waiting past events survive a restart in waiting.bin.
  bool busy() const { return sensors_.anyActive(); }

#ifdef CAM_TEST_HOOKS  // only in the PC builds, for the tests
  void endAlerts();
  void forgetWaiting();  // the past events waiting, so each test starts with none
  void setNvrGoneMs(uint32_t ms);
  void setMinuteMs(uint32_t ms) { minuteMs_ = ms; }
  void setBusyAlerts(int n) { busyAlerts_ = n; }
  void setOverdueMs(uint32_t ms) { overdueMs_ = ms; }
#endif

 private:
  uint32_t holdFor(int id) const;
  bool applyReport(int id, const S2oReport& report, uint32_t now, bool present = true);
  void logEvent(int id, const S2oReport& report, bool delayed, CamEventKind kind = CAM_EVENT_REPORT);
  void addEvent(const char* sensor, const char* text, const S2oReport& report, bool delayed, CamEventKind kind, uint32_t offS = S2O_AGE_UNKNOWN,
                time_t received = 0);  // 0: now
  // The hub's own events from before the clock is set, logged back-dated once it is (and sent at once). Not sensors':
  // theirs must be saved before their report is confirmed.
  struct EarlyEvent {
    std::string detail;
    bool flag;
    CamEventKind kind;
    uint32_t offS, at;
  };
  std::vector<EarlyEvent> early_;
  void logEarly(uint32_t now);
  void hubEvent(CamEventKind kind, const std::string& detail, uint32_t offS, const std::string& message, bool flag = false);
  void checkNvr(uint32_t now);
  void noteHubStart(uint32_t now);
  static const int RESTART_LOOP_STARTS = 3;                                  // unplanned starts within an hour that count as restarting often
  void startAlert(int id, bool delayed, uint32_t now, bool replay = false);  // an alert that is a new NVR record, to be checked as delivered
  void healthAlert(int id, CamEventKind kind, uint32_t now);
  bool persist();
  void saveWaiting();
  void loadWaiting();
  void writeAlive(uint32_t now);
  void restoreHeard(uint32_t now);  // once the clock is set: see HEARD_FILE
  bool heardRestored_ = false;
  void serviceDelayed(uint32_t now);
  void noteSignal(int id, int8_t rssi);
  void checkJamming(uint32_t now);
  void queueDelayed(int id, const S2oReport& r, uint32_t now);
  void interruptPastEvent(uint32_t now);
  bool quietNow(int id) const;
  // How an alert is logged when the arm mode holds it back from the NVR, or CAM_EVENT_REPORT when it counts.
  CamEventKind heldAs(int id, const S2oReport& r, uint32_t now) const;
  void rearmWhenDue(uint32_t now);
  void nodeInfoPacket(const uint8_t mac[6], const uint8_t* data, int len, bool sealed);  // sealed: opened, without a signature
  void nodeEvent(int id, CamEventKind kind, bool send);
  void sealedPacket(const uint8_t mac[6], const uint8_t* data, int len, int8_t rssi);
  S2oForNode forNode(int id) const;  // what goes to a node with each confirmation
  void noteBattery(int id, uint8_t percent);
  void noteSolar(int id);  // a reading of a node that says its charging, from its info, into its solar.txt
  uint32_t freshNumber();
#ifdef CAM_TEST_HOOKS
 public:
  bool testTakeSeal(uint32_t& n) { return takeSeal(n); }  // for the unit tests

 private:
#endif

  const CamConfig& cfg_;
  CamChip* chip_;
  CamRadio* radio_;
  CamStore* store_;
  CamStorage& storage_;
  CamSensorTable& table_;  // the alarm is the one part that changes it
  const CamNodeImages& images_;
  const CamWeather* weather_ = nullptr;
  CamAlarmOutside& outside_;
  std::function<uint32_t()> millis_;
  CamMemoryFailures& failures_;

  SensorBoard sensors_;
  CamEventLog log_;

  // Waiting to be sent once the reports are saved. A fixed table, so an alert is confirmed even when memory has run out.
  struct Confirmation {
    uint8_t mac[6];
    uint8_t len;
    bool usualMode;  // in the usual mode even to a node answered in Long Range (cam_confirm_rules.h)
    uint8_t message[S2O_SEALED_EXTRA + S2O_CONFIRMATION_LEN_MAX];
  };
  static const int MAX_CONFIRMATIONS = 32;
  uint32_t unsavedSince_ = 0;  // saves have failed since then, by millis; 0 while they work
  uint32_t confirmUnsavedMs_ = CAM_CONFIRM_UNSAVED_MS;
  Confirmation confirmations_[MAX_CONFIRMATIONS] = {};
  int confirmCount_ = 0;
  uint32_t sealNumber_ = 0;    // for the hub's sealed messages; see CamStore::sealReserve
  uint32_t sealReserved_ = 0;  // the first not reserved yet
  bool sealKept_ = true;       // the numbers up to sealReserved_ are saved as reserved
  uint32_t freshCount_ = 0;    // mixed into fresh numbers where the chip has no random source
  bool takeSeal(uint32_t& number);

  std::vector<CamDeliveryWatch::Missed> notGot_;  // reserved at the start, so checking deliveries never asks for memory
  bool waitingDirty_ = false;                     // the alerts waiting for an NVR record changed since they were saved
  bool waitingSaveFailed_ = false;
  CamDelayedQueue delayed_;
  int playingId_ = 0;  // the sensor whose past event is playing, and that past event
  CamDelayed playing_;
  CamDeliveryWatch delivery_;    // whether each alert reached the NVR, and those it missed
  bool pendingChanged_ = false;  // a new alert awaits its check; saved with the report that started it
  uint32_t nextDelayedAt_ = 0;
  bool delayedGap_ = false;
  uint32_t nvrSeenAt_ = 0;  // when the NVR was last listening, or the hub started
  bool nvrGone_ = false;
  uint32_t nvrGoneMs_ = CAM_NVR_GONE_MS;  // a test may shorten it
  CamJamWatch jam_;
  time_t lastTestAt_ = 0;
  int busyAlerts_ = CAM_BUSY_ALERTS;  // a test may change these two
  uint32_t overdueMs_ = 0;

  // See CamConfig::armMode.
  CamArmMode armMode_;
  int64_t disarmedUntil_;
  bool healthAlarm_;
  uint32_t rearmMinutes_;
  // When perimeter sensors stopped counting (the hub was disarmed), and interior ones (it left armed away).
  uint32_t perimeterOffAt_ = 0, interiorOffAt_ = 0;
  // A timed disarm: when it ends on the millisecond clock, known when it began in this run.
  bool disarmEndKnown_ = false;
  uint32_t disarmEndsAt_ = 0;
  uint32_t minuteMs_ = 60000;

  uint32_t beganAt_ = 0;
  bool networkSeen_ = false;
  bool startNoted_ = false;
  time_t lastAlive_ = 0;  // the last time the previous run knew it was running, from storage; 0 when unknown
  uint32_t aliveAt_ = 0;
  bool aliveWritten_ = false;
};
