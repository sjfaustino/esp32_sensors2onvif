// CamAlarm on its own: a folder of sensors, a clock the test moves, and stand-ins for the rest of the hub. Each test
// follows what the alarm decides, without HTTP or sockets in between.
#include "tests.h"
#include "cam_alarm.h"

namespace {

// The rest of the hub, as the alarm sees it: whether the NVR is listening, and what was sent to the webhook.
struct Outside : CamAlarmOutside {
  bool listening = true;
  bool shown = true;  // false: listening, but this alert never got to it, as when its push is lost
  std::vector<CamEventKind> hooks;
  bool nvrListening(uint32_t) const override { return listening; }
  bool nvrToldSince(uint32_t) const override { return listening && shown; }
  bool downloadingHistory() const override { return false; }
  void notifyHook(int, CamEventKind kind, bool) override { hooks.push_back(kind); }
  std::string hubMessage;  // the last hub event's notification
  void notifyHubHook(CamEventKind, const std::string&, const std::string& message) override { hubMessage = message; }
  void sensorReset(int) override {}
  void sensorsRescanned(bool) override {}
  int sent(CamEventKind kind) const {
    int n = 0;
    for (CamEventKind k : hooks) n += k == kind;
    return n;
  }
};

// A chip whose wall clock the test sets: a date in November 2026 to begin with.
struct Chip : CamChip {
  time_t wall = 1794000000;
  time_t wallTime() override { return wall; }
  bool local = false;  // the local clock, as UTC; else not set, as quiet hours then never apply
  int localMinute() override { return local ? (int)((wall / 60) % 1440) : -1; }
};

// Keeps the arm mode as the board would, so a test can start the next alarm from it.
struct Store : CamStore {
  CamArmMode mode = CAM_ARMED_AWAY;
  int64_t until = 0;
  bool armedSave(CamArmMode m, int64_t u) override {
    mode = m;
    until = u;
    return true;
  }
  std::vector<uint32_t> reserved;
  bool saves = true;  // false: flash refuses the reservation
  bool sealReserve(uint32_t next) override {
    if (saves) reserved.push_back(next);
    return saves;
  }
};

const uint8_t DOOR[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x01};
const uint8_t STRANGER[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};

std::string emptyFolder(const char* name) {
  std::string path = std::string(getenv("TEMP") ? getenv("TEMP") : "/tmp") + "/" + name;
  CamStorage(path).removeTree("");
  CamStorage(path).makeDirs("");
  return path;
}

// An alarm with its own folder, made for the test and emptied first. Sensors are added before start(), as folders.
// Records what the alarm asks of the radio for Long Range.
struct Radio : CamRadio {
  bool allowed = false;
  std::string longRange;  // the nodes answered in it, each as its folder and a space
  void allowLongRange() override { allowed = true; }
  void espNowLongRange(const uint8_t mac[6], bool on) override {
    std::string m = camMacText(mac) + " ";
    size_t at = longRange.find(m);
    if (on && at == std::string::npos) longRange += m;
    if (!on && at != std::string::npos) longRange.erase(at, m.size());
  }
};

struct Rig {
  uint32_t now = 1000;
  CamConfig cfg;
  Chip chip;
  Radio radio;
  Store store;
  Outside outside;
  CamStorage storage;
  CamNodeImages images{storage};
  CamSensorTable table{cfg, storage};
  CamMemoryFailures failures;
  CamAlarm alarm;
  // start: the start-up settings, which the alarm reads as it is made.
  explicit Rig(const char* folder, const CamConfig& start = CamConfig())
      : cfg(start), storage(emptyFolder(folder)), alarm(cfg, chip, radio, store, storage, table, images, outside, failures, [this] { return now; }) {}
  // A rig on the folder another left, as after a restart, with the settings it starts with. The clock starts again, as
  // millis() does; the wall clock is the same date until the test moves it.
  Rig(const Rig& before, const CamConfig& start)
      : cfg(start), storage(before.storage), alarm(cfg, chip, radio, store, storage, table, images, outside, failures, [this] { return now; }) {}

  void sensor(const char* path, const char* settings = nullptr) {
    storage.makeDirs(path);
    if (settings) storage.writeFile(std::string(path) + "/sensor.txt", settings, strlen(settings));
  }
  void start() { alarm.begin(); }
  int report(const uint8_t mac[6], uint8_t input, bool active, uint32_t ageS = 0, uint8_t battery = S2O_BATTERY_UNKNOWN) {
    S2oReport r;
    r.active = active;
    r.age = ageS;
    r.battery = battery;
    return alarm.webReport(mac, input, r);
  }
  void run(uint32_t ms) {  // the loop's passes, every 10 ms
    for (uint32_t end = now + ms; (int32_t)(now - end) < 0;) {
      now += 10;
      alarm.tick(now);
    }
  }
  int id(uint8_t input = 1) const { return table.findSlot(DOOR, input); }
  bool on(uint8_t input = 1) const { return alarm.board().active(id(input)); }
  bool past(uint8_t input = 1) const { return alarm.board().pastEvent(id(input)); }
  int logged(CamEventKind kind) const {
    int n = 0;
    for (int i = 0; i < alarm.log().count(); i++) n += alarm.log().recent(i).kind == kind;
    return n;
  }
};

}  // namespace

static void an_alert_from_a_known_sensor_is_raised_logged_and_sent() {
  Rig r("cam_alarm_raised");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  TEST_ASSERT_EQUAL(200, r.report(DOOR, 1, true));
  TEST_ASSERT_TRUE(r.on());
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_REPORT));
  TEST_ASSERT_EQUAL(1, r.outside.sent(CAM_EVENT_REPORT));
  TEST_ASSERT_EQUAL(404, r.report(STRANGER, 1, true));  // no folder, so not a sensor
  TEST_ASSERT_EQUAL(404, r.report(DOOR, 2, true));      // nor another input of a known node
}

static void an_alert_lasts_its_hold_even_when_the_sensor_clears_at_once() {
  Rig r("cam_alarm_hold");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  r.report(DOOR, 1, true);
  r.report(DOOR, 1, false);
  r.run(9000);
  TEST_ASSERT_TRUE(r.on());
  r.run(2000);
  TEST_ASSERT_FALSE(r.on());
  TEST_ASSERT_EQUAL(2, r.logged(CAM_EVENT_REPORT));  // the activation and the clear
}

static void disarmed_an_alert_is_logged_but_not_raised() {
  Rig r("cam_alarm_disarmed");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  TEST_ASSERT_TRUE(r.alarm.setArmMode(CAM_DISARMED, "the test"));
  r.run(100);
  r.report(DOOR, 1, true);
  TEST_ASSERT_FALSE(r.on());
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_DISARMED_ALERT));
  TEST_ASSERT_EQUAL(0, r.outside.sent(CAM_EVENT_REPORT));
}

static void armed_home_holds_back_interior_sensors_only() {
  Rig r("cam_alarm_home");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.sensor("AA-BB-CC-DD-EE-01/2", "zone=interior\n");
  r.start();
  TEST_ASSERT_TRUE(r.alarm.setArmMode(CAM_ARMED_HOME, "the test"));
  r.run(100);
  r.report(DOOR, 2, true);
  TEST_ASSERT_FALSE(r.on(2));
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_HOME_ALERT));
  r.report(DOOR, 1, true);
  TEST_ASSERT_TRUE(r.on(1));
}

static void a_report_of_something_before_the_disarm_still_counts() {
  Rig r("cam_alarm_before_disarm");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  r.run(60000);
  r.alarm.setArmMode(CAM_DISARMED, "the test");
  r.run(1000);
  r.report(DOOR, 1, true, 20);  // happened 20 s ago, while still armed
  TEST_ASSERT_TRUE(r.on());
  TEST_ASSERT_EQUAL(0, r.logged(CAM_EVENT_DISARMED_ALERT));
}

static void a_timed_disarm_arms_away_again_by_itself() {
  Rig r("cam_alarm_timed");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  r.alarm.setMinuteMs(10);
  TEST_ASSERT_TRUE(r.alarm.setArmMode(CAM_DISARMED, "the test", 5));  // 50 ms on this clock
  r.run(30);
  TEST_ASSERT_FALSE(r.alarm.armed());
  TEST_ASSERT_TRUE(r.alarm.disarmSecondsLeft(r.now) >= 0);
  r.run(30);
  TEST_ASSERT_EQUAL(CAM_ARMED_AWAY, r.alarm.armMode());
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_ARMED));
}

static void an_alert_the_nvr_missed_is_logged_and_replayed_once_it_listens() {
  Rig r("cam_alarm_missed");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  r.outside.listening = false;
  r.report(DOOR, 1, true);
  r.run(CAM_DELIVERY_PROOF_MS + 1000);
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_NOT_DELIVERED));
  TEST_ASSERT_EQUAL(1, r.outside.sent(CAM_EVENT_NOT_DELIVERED));
  r.run(10000);  // the live alert is over
  TEST_ASSERT_FALSE(r.on());
  r.outside.listening = true;
  r.run(100);
  TEST_ASSERT_TRUE(r.past());  // played again, as a past event
}

// An NVR that seemed to be listening but was never shown this alert, as when its push failed after the last one got
// there, did not get it: the alert is kept as missed and plays again, rather than being taken as delivered.
static void an_alert_never_shown_to_a_listening_nvr_is_missed() {
  Rig r("cam_alarm_unshown");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  r.outside.shown = false;
  r.report(DOOR, 1, true);
  r.run(CAM_DELIVERY_PROOF_MS - 1000);
  TEST_ASSERT_EQUAL(0, r.logged(CAM_EVENT_NOT_DELIVERED));  // still time for it to get there
  r.run(2000);
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_NOT_DELIVERED));
  r.run(100);  // the live alert is over, and the NVR is listening, so it plays again
  TEST_ASSERT_TRUE(r.past());
}

// A firmware tried on one node first reaches the others only while that node is well: still on the hub, still running
// it, not undone, and heard, not silent. A day of it alone is no proof, as one it broke goes silent.
static void a_pilot_the_firmware_broke_holds_it_from_the_others() {
  Rig r("cam_alarm_pilot");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  CamNodeImage f;
  f.chip = 13;
  f.version = "4b5c6d7";
  f.number = 77;
  TEST_ASSERT_NULL(r.alarm.pilotTrouble(f));  // no pilot: every node at once
  f.pilot = "02-00-00-00-00-55";
  TEST_ASSERT_EQUAL_STRING("gone", r.alarm.pilotTrouble(f));
  f.pilot = "AA-BB-CC-DD-EE-01";
  TEST_ASSERT_NULL(r.alarm.pilotTrouble(f));  // its day has not begun
  f.pilotRan = 1794000000;
  CamNodeInfo& info = r.table.nodeOf(r.id()).info;
  info.version = "4a00000";
  TEST_ASSERT_EQUAL_STRING("not-running", r.alarm.pilotTrouble(f));
  info.version = f.version;
  r.table.healthOf(r.id()).heard = false;
  TEST_ASSERT_EQUAL_STRING("not-heard", r.alarm.pilotTrouble(f));
  r.report(DOOR, 1, false);
  TEST_ASSERT_NULL(r.alarm.pilotTrouble(f));  // well
  r.table.healthOf(r.id()).silent = true;
  TEST_ASSERT_EQUAL_STRING("silent", r.alarm.pilotTrouble(f));
  r.table.healthOf(r.id()).silent = false;
  info.refused = f.number;
  TEST_ASSERT_EQUAL_STRING("undone", r.alarm.pilotTrouble(f));
}

// The end of an update the hub offered is logged, whichever way it went: a node that gave up partway once for each
// firmware, as it tries again after each report; and only a failure is sent.
static void how_a_node_update_ended_is_logged() {
  CamConfig start;
  start.espNowKey = "shared-key";
  Rig r("cam_alarm_update_end", start);
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  std::string image(3000, '\x11');
  image[0] = '\xE9', image[12] = 13, image[13] = 0;
  const char mark[] = S2O_NODE_IMAGE_MARK "4b5c6d7";
  image.replace(1500, sizeof(mark), mark, sizeof(mark));
  CamNodeImage saved;
  TEST_ASSERT_TRUE(r.images.begin() && r.images.write(image.data(), image.size()));
  TEST_ASSERT_EQUAL(CamNodeImages::SAVED, r.images.finish(true, saved));
  auto say = [&](const char* version, uint32_t refused) {
    S2oInfo i;
    i.chip = 13;
    i.refused = refused;
    s2oSetText(i.version, version);
    uint8_t body[S2O_INFO_MAX];
    int n = s2oInfoBody(i, body);
    const std::string& key = r.table.keyFor(&r.table.nodeOf(r.id()));
    std::string sig = camPacketSignature(DOOR, body, n, key);
    memcpy(body + n, sig.data(), sig.size());
    r.alarm.espNowReport(DOOR, body, n + (int)sig.size(), -50);
  };
  auto fetch = [&](uint32_t upTo) {
    r.alarm.updateAsked(r.id(), (uint32_t)image.size());
    r.alarm.updateReached(r.id(), 0, upTo);
    r.run(CAM_UPDATE_IDLE_MS + 1000);
  };
  say("3f2a1b0", 0);  // the first the hub hears of it
  fetch(800);
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_NODE_UPDATE_STOPPED));
  TEST_ASSERT_EQUAL(1, r.outside.sent(CAM_EVENT_NODE_UPDATE_STOPPED));
  fetch(1600);  // tried again after a report, and stopped again: once is enough
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_NODE_UPDATE_STOPPED));
  fetch((uint32_t)image.size());  // all of it: the node restarts into it, and says how that went
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_NODE_UPDATE_STOPPED));
  say("4b5c6d7", 0);
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_NODE_UPDATED));
  TEST_ASSERT_EQUAL(0, r.outside.sent(CAM_EVENT_NODE_UPDATED));
  say("4b5c6d7", 0);  // said again: nothing new
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_NODE_UPDATED));
  say("3f2a1b0", r.images.forChip(13)->number);  // went back, as the new one never reached the hub
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_NODE_UPDATE_UNDONE));
  TEST_ASSERT_EQUAL(1, r.outside.sent(CAM_EVENT_NODE_UPDATE_UNDONE));
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_NODE_UPDATED));  // going back is not an update
}

// Hourly signal reaches signal.txt at a later hour's report; lost alerts are told once per rise in the count; Long Range
// set on the hub turns it on in the radio, and answers the node in it once it says it sends so.
static void signal_hours_lost_alerts_and_long_range() {
  CamConfig start;
  start.espNowKey = "shared-key";
  Rig r("cam_alarm_signal", start);
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  const std::string& key = r.cfg.espNowKey;
  S2oKey k = {(const uint8_t*)key.data(), key.size()};
  uint32_t counter = 0;
  auto report = [&](int8_t rssi) {
    S2oReport rep;
    rep.counter = ++counter;
    uint8_t body[S2O_REPORT_MAX];
    int n = s2oAddSignature(k, DOOR, body, s2oReportBody(rep, body));
    r.alarm.espNowReport(DOOR, body, n, rssi);
  };
  auto say = [&](uint16_t lost, bool longRange) {
    S2oInfo i;
    i.chip = 13;
    s2oSetText(i.version, "v0.6.0");
    i.hasHardware = i.hasFresh = i.hasExtras = true;
    i.lost = lost;
    i.longRange = longRange;
    uint8_t body[S2O_INFO_MAX];
    int n = s2oAddSignature(k, DOOR, body, s2oInfoBody(i, body));
    r.alarm.espNowReport(DOOR, body, n, -50);
  };
  const time_t hour = (r.chip.wall / 3600 + 1) * 3600;
  r.chip.wall = hour + 10;
  report(-60);
  report(-70);
  std::string text;
  TEST_ASSERT_FALSE(r.storage.readFile("AA-BB-CC-DD-EE-01/signal.txt", text, 8192));  // the hour is not over
  r.chip.wall = hour + 3600 + 5;
  report(-50);
  TEST_ASSERT_TRUE(r.storage.readFile("AA-BB-CC-DD-EE-01/signal.txt", text, 8192));
  TEST_ASSERT_EQUAL_STRING((std::to_string((long long)hour) + " -65 -70\n").c_str(), text.c_str());

  say(0, false);  // the first the hub hears of it
  say(2, false);
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_NODE_ALERTS_LOST));
  TEST_ASSERT_EQUAL(1, r.outside.sent(CAM_EVENT_NODE_ALERTS_LOST));
  say(2, false);  // the same count again
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_NODE_ALERTS_LOST));
  say(3, false);
  TEST_ASSERT_EQUAL(2, r.logged(CAM_EVENT_NODE_ALERTS_LOST));

  TEST_ASSERT_FALSE(r.radio.allowed);
  r.storage.writeFile("AA-BB-CC-DD-EE-01/node.txt", "lr=1\n", 5);
  r.alarm.rescan();
  TEST_ASSERT_TRUE(r.radio.allowed);
  TEST_ASSERT_TRUE(r.radio.longRange.empty());  // the node does not send so yet, so it is answered as before
  say(3, true);
  TEST_ASSERT_EQUAL_STRING("AA-BB-CC-DD-EE-01 ", r.radio.longRange.c_str());
  say(3, false);
  TEST_ASSERT_EQUAL_STRING("", r.radio.longRange.c_str());
}

// A node's signal far below its own usual for two hours in a row is logged and sent once, after a day of hours to know
// its usual by; one low hour is not enough, and it may be sent again only once it was back near its usual.
static void a_signal_drop_against_its_own_week_is_sent_once() {
  CamConfig start;
  start.espNowKey = "shared-key";
  Rig r("cam_alarm_signal_drop", start);
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  const std::string& key = r.cfg.espNowKey;
  S2oKey k = {(const uint8_t*)key.data(), key.size()};
  uint32_t counter = 0;
  time_t hour = (r.chip.wall / 3600 + 1) * 3600;
  auto hourAt = [&](int8_t rssi) {  // a report in the next hour, which writes the hour before
    r.chip.wall = hour + 10;
    hour += 3600;
    S2oReport rep;
    rep.counter = ++counter;
    uint8_t body[S2O_REPORT_MAX];
    int n = s2oAddSignature(k, DOOR, body, s2oReportBody(rep, body));
    r.alarm.espNowReport(DOOR, body, n, rssi);
  };
  for (int i = 0; i < 30; i++) hourAt(-55);
  hourAt(-70);  // one low hour, then back
  hourAt(-55);
  hourAt(-56);
  TEST_ASSERT_EQUAL(0, r.logged(CAM_EVENT_SIGNAL_DROPPED));
  hourAt(-70);
  hourAt(-71);
  hourAt(-56);  // writes the second low hour
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_SIGNAL_DROPPED));
  TEST_ASSERT_EQUAL(1, r.outside.sent(CAM_EVENT_SIGNAL_DROPPED));
  hourAt(-70);  // writes the hour back near its usual, which ends it
  TEST_ASSERT_FALSE(r.table.nodeOf(r.id()).signalDropped);
  hourAt(-70);
  hourAt(-70);
  TEST_ASSERT_EQUAL(2, r.logged(CAM_EVENT_SIGNAL_DROPPED));
  hourAt(-70);
  TEST_ASSERT_EQUAL(2, r.logged(CAM_EVENT_SIGNAL_DROPPED));  // still low: once
}

static void a_late_report_plays_as_a_past_event_of_its_own() {
  Rig r("cam_alarm_late");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  r.report(DOOR, 1, true, 120);  // two minutes old: past the 30 s after which a report is a past event
  TEST_ASSERT_TRUE(r.alarm.log().recent(0).delayed);
  r.run(100);
  TEST_ASSERT_TRUE(r.past());
  TEST_ASSERT_EQUAL(0, r.alarm.delayedCount());
}

static void a_live_alert_pauses_a_past_event_which_plays_in_full_afterwards() {
  Rig r("cam_alarm_interrupt");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.sensor("AA-BB-CC-DD-EE-01/2");
  r.start();
  r.report(DOOR, 1, true, 120);
  r.run(100);
  TEST_ASSERT_TRUE(r.past(1));
  r.report(DOOR, 2, true);  // live
  TEST_ASSERT_FALSE(r.on(1));
  TEST_ASSERT_TRUE(r.on(2));
  TEST_ASSERT_EQUAL(1, r.alarm.delayedCount());  // back in the queue
  r.run(10000 + CAM_PAST_GAP_MS + 1000);
  TEST_ASSERT_TRUE(r.past(1));
}

// HTTP carries neither a paired node's key nor the hub's number, so a report over it raises the alert but does not count
// as the node being there: otherwise anyone with the shared token could keep a stolen node from going silent.
static void an_http_report_does_not_keep_a_paired_node_alive() {
  Rig r("cam_alarm_http_paired");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  std::string pairing = "public=" + std::string(2 * S2O_X25519_LEN, '1') + "\nkey=" + std::string(2 * S2O_NODE_KEY_LEN, '2') + "\n";
  r.storage.writeFile("AA-BB-CC-DD-EE-01/pairing.txt", pairing.data(), pairing.size());
  r.start();
  TEST_ASSERT_TRUE(r.table.nodeOf(r.id()).paired);
  TEST_ASSERT_EQUAL(200, r.report(DOOR, 1, true, 0, 80));
  TEST_ASSERT_TRUE(r.on());  // the alert counts
  TEST_ASSERT_FALSE(r.table.healthOf(r.id()).heard);
  TEST_ASSERT_EQUAL(S2O_BATTERY_UNKNOWN, r.table.healthOf(r.id()).battery);

  Rig plain("cam_alarm_http_plain");  // a node on the shared key is taken at its word, over HTTP as over ESP-NOW
  plain.sensor("AA-BB-CC-DD-EE-01/1");
  plain.start();
  plain.report(DOOR, 1, true, 0, 80);
  TEST_ASSERT_TRUE(plain.table.healthOf(plain.id()).heard);
  TEST_ASSERT_EQUAL(80, plain.table.healthOf(plain.id()).battery);
}

// Only deleting a node's pairing file unpairs it: one damaged, or unreadable for a moment, keeps the key the hub has,
// so the node's signed alerts are not refused meanwhile.
static void a_damaged_pairing_file_keeps_the_key_and_a_deleted_one_unpairs() {
  Rig r("cam_alarm_pairing_kept");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  std::string pairing = "public=" + std::string(2 * S2O_X25519_LEN, '1') + "\nkey=" + std::string(2 * S2O_NODE_KEY_LEN, '2') + "\n";
  r.storage.writeFile("AA-BB-CC-DD-EE-01/pairing.txt", pairing.data(), pairing.size());
  r.start();
  TEST_ASSERT_TRUE(r.table.nodeOf(r.id()).paired);
  std::string key = r.table.nodeOf(r.id()).key;
  r.storage.writeFile("AA-BB-CC-DD-EE-01/pairing.txt", "public=zz\n", 10);
  r.alarm.rescan();
  TEST_ASSERT_TRUE(r.table.nodeOf(r.id()).paired);
  TEST_ASSERT_TRUE(r.table.nodeOf(r.id()).key == key);
  r.storage.removeTree("AA-BB-CC-DD-EE-01/pairing.txt");
  r.alarm.rescan();
  TEST_ASSERT_FALSE(r.table.nodeOf(r.id()).paired);
  TEST_ASSERT_TRUE(r.table.nodeOf(r.id()).key.empty());
}

// A sender without a folder is listed for the page only when its report is correctly signed, so made-up senders cannot
// fill the list and push a real new node off it.
static void only_a_correctly_signed_stranger_is_listed() {
  CamConfig start;
  start.espNowKey = "shared-key";
  Rig r("cam_alarm_strangers", start);
  r.start();
  uint8_t p[S2O_REPORT_HEAD + 8] = {S2O_REPORT, 1, 1, 90, 4, 3, 2, 1};
  std::string sig = camPacketSignature(STRANGER, p, S2O_REPORT_HEAD, "another-key");
  memcpy(p + S2O_REPORT_HEAD, sig.data(), 8);
  r.alarm.espNowReport(STRANGER, p, sizeof(p), -60);
  TEST_ASSERT_FALSE(r.table.unknown()[0].used);
  sig = camPacketSignature(STRANGER, p, S2O_REPORT_HEAD, "shared-key");
  memcpy(p + S2O_REPORT_HEAD, sig.data(), 8);
  r.alarm.espNowReport(STRANGER, p, sizeof(p), -60);
  TEST_ASSERT_TRUE(r.table.unknown()[0].used);
  TEST_ASSERT_EQUAL(-60, r.table.unknown()[0].rssi);
}

// Busy while an alert is on, live or a past event playing, so a scheduled restart holds off until it has ended. A past
// event still waiting does not count: waiting.bin keeps it through a restart.
static void the_alarm_is_busy_while_an_alert_is_on() {
  Rig r("cam_alarm_busy");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  TEST_ASSERT_FALSE(r.alarm.busy());
  r.report(DOOR, 1, true);
  TEST_ASSERT_TRUE(r.alarm.busy());
  r.report(DOOR, 1, false);
  r.run(11000);  // past its hold
  TEST_ASSERT_FALSE(r.alarm.busy());
  r.report(DOOR, 1, true, 120);  // a past event
  r.run(100);
  TEST_ASSERT_TRUE(r.past());
  TEST_ASSERT_TRUE(r.alarm.busy());
  r.run(60000);
  TEST_ASSERT_FALSE(r.past());
  TEST_ASSERT_FALSE(r.alarm.busy());
}

// Silence counts from the last report through restarts, not from the start; once told, a restart does not tell it again.
static void silence_counts_from_the_last_report_through_restarts() {
  CamConfig quick;
  quick.silentMs = 30 * 60 * 1000;
  Rig before("cam_alarm_heard", quick);
  before.chip.wall = 1794000000;
  before.sensor("AA-BB-CC-DD-EE-01/1");
  before.start();
  before.alarm.networkUp();
  before.report(DOOR, 1, false);
  before.run(1000);  // the start noted; the time and the last report written
  TEST_ASSERT_TRUE(before.storage.exists("heard.bin"));
  Rig after(before, quick);  // restarted 25 minutes later; the sensor said nothing since
  after.chip.wall = before.chip.wall + 25 * 60;
  after.start();
  after.alarm.networkUp();
  after.run(1000);
  TEST_ASSERT_EQUAL(0, after.outside.sent(CAM_EVENT_SILENT));
  TEST_ASSERT_TRUE(after.table.healthOf(after.id()).heard);  // not "never": its last report is known
  // Told 30 minutes after its last report, less the 10 between writes, so never early: 15 minutes after this start,
  // where counting from the start would wait the whole 30.
  after.run(15 * 60 * 1000 + 2000);
  TEST_ASSERT_EQUAL(1, after.outside.sent(CAM_EVENT_SILENT));
  after.run(CAM_ALIVE_EVERY_MS);  // written as told
  Rig again(after, quick);
  again.chip.wall = after.chip.wall + 30 * 60;
  again.start();
  again.alarm.networkUp();
  again.run(60 * 1000);
  TEST_ASSERT_TRUE(again.table.healthOf(again.id()).silent);
  TEST_ASSERT_EQUAL(0, again.outside.sent(CAM_EVENT_SILENT));  // told before the restart, not again
}

static void a_sensor_never_heard_is_reported_silent_once() {
  CamConfig quick;
  quick.silentMs = 1000;
  Rig r("cam_alarm_silent", quick);
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  r.run(900);
  TEST_ASSERT_EQUAL(0, r.logged(CAM_EVENT_SILENT));
  r.run(200);
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_SILENT));
  TEST_ASSERT_EQUAL(1, r.outside.sent(CAM_EVENT_SILENT));
  TEST_ASSERT_TRUE(r.table.healthOf(r.id()).silent);
  TEST_ASSERT_FALSE(r.on());  // and raises no alarm unless asked to
  r.run(5000);
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_SILENT));
  r.report(DOOR, 1, false);  // heard again
  TEST_ASSERT_FALSE(r.table.healthOf(r.id()).silent);
}

static void a_silent_sensor_can_raise_the_alarm_when_asked_to() {
  CamConfig quick;
  quick.silentMs = 1000;
  Rig r("cam_alarm_silent_alarm", quick);
  r.alarm.setHealthAlarm(true);  // as the page turns it on
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  r.run(1100);
  TEST_ASSERT_TRUE(r.on());
}

static void a_sensor_firing_too_often_is_reported_once() {
  Rig r("cam_alarm_busy");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  r.alarm.setBusyAlerts(3);
  for (int i = 0; i < 5; i++) {
    r.report(DOOR, 1, true);
    r.report(DOOR, 1, false);
  }
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_BUSY_SENSOR));
  TEST_ASSERT_EQUAL(1, r.outside.sent(CAM_EVENT_BUSY_SENSOR));
}

static void a_test_alert_takes_the_whole_path_even_disarmed() {
  Rig r("cam_alarm_test_alert");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  r.alarm.setArmMode(CAM_DISARMED, "the test");
  TEST_ASSERT_TRUE(r.alarm.testAlert(r.id()));
  TEST_ASSERT_TRUE(r.on());
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_TEST_ALERT));
  TEST_ASSERT_FALSE(r.alarm.testAlert(0));
  TEST_ASSERT_FALSE(r.alarm.testAlert(CAM_MAX_SENSORS + 1));
}

static void an_alert_waiting_for_the_nvr_is_replayed_after_a_restart() {
  Rig before("cam_alarm_restart");
  before.sensor("AA-BB-CC-DD-EE-01/1");
  before.start();
  before.outside.listening = false;
  before.report(DOOR, 1, true);  // saved with its pending check before it was confirmed
  Rig after(before, CamConfig());
  after.start();
  after.run(100);
  TEST_ASSERT_TRUE(after.past());  // the NVR may never have got it, so it plays again
}

static void a_deleted_sensor_is_unknown_after_the_table_is_read_again() {
  Rig r("cam_alarm_deleted");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  TEST_ASSERT_EQUAL(200, r.report(DOOR, 1, true));
  r.storage.removeTree("AA-BB-CC-DD-EE-01");
  r.alarm.rescan();
  TEST_ASSERT_EQUAL(0, r.id());
  TEST_ASSERT_FALSE(r.alarm.board().anyActive());  // its alert goes with it
  TEST_ASSERT_EQUAL(404, r.report(DOOR, 1, true));
}

static void a_timed_disarm_that_ends_while_the_hub_is_off_is_over_at_the_start() {
  Rig before("cam_alarm_timed_restart");
  before.sensor("AA-BB-CC-DD-EE-01/1");
  before.start();
  TEST_ASSERT_TRUE(before.alarm.setArmMode(CAM_DISARMED, "the test", 5));
  TEST_ASSERT_EQUAL((int64_t)before.chip.wall + 300, before.store.until);  // kept as a time of day, to outlast a restart
  CamConfig kept;
  kept.armMode = before.store.mode;
  kept.disarmedUntil = before.store.until;
  Rig early(before, kept);  // back after 100 s: 200 s still to go
  early.chip.wall = before.chip.wall + 100;
  early.start();
  early.run(100);
  TEST_ASSERT_FALSE(early.alarm.armed());
  TEST_ASSERT_EQUAL(200, early.alarm.disarmSecondsLeft(early.now));
  Rig late(before, kept);  // back after 10 minutes: the disarm is over
  late.chip.wall = before.chip.wall + 600;
  late.start();
  late.run(100);
  TEST_ASSERT_EQUAL(CAM_ARMED_AWAY, late.alarm.armMode());
}

static void the_start_is_logged_with_how_long_the_hub_was_off() {
  Rig before("cam_alarm_off_time");
  before.start();
  before.alarm.networkUp();
  before.run(100);  // logs its own start, then the time it is still running
  Rig after(before, CamConfig());
  after.chip.wall = before.chip.wall + 300;
  after.start();
  after.alarm.networkUp();
  after.run(100);
  const CamEvent& e = after.alarm.log().recent(0);
  TEST_ASSERT_EQUAL(CAM_EVENT_HUB_STARTED, e.kind);
  TEST_ASSERT_EQUAL(300, e.offS);
  TEST_ASSERT_TRUE(e.active);  // not asked for, so worth a look
}

// The NVR not listening when the hub restarted: its listening again after the restart is logged, as it would have
// been without one, and its not listening is not logged again.
static void the_nvr_listening_again_after_a_restart_is_logged() {
  Rig before("cam_alarm_nvr_back");
  before.outside.listening = false;
  before.start();
  before.run(4 * 60 * 1000);
  TEST_ASSERT_EQUAL(1, before.logged(CAM_EVENT_NVR_GONE));
  Rig after(before, CamConfig());
  after.outside.listening = false;
  after.start();
  after.run(4 * 60 * 1000);
  TEST_ASSERT_EQUAL(1, after.logged(CAM_EVENT_NVR_GONE));  // the one from before, not a second
  after.outside.listening = true;
  after.run(100);
  TEST_ASSERT_EQUAL(1, after.logged(CAM_EVENT_NVR_BACK));
}

// The hub's own events in its first seconds, before the clock is set, are logged with their times once it is, and
// sent at once all the same; the history had kept them without a time for good.
static void the_hubs_early_events_wait_for_the_clock() {
  Rig r("cam_alarm_early");
  r.chip.wall = 1000;  // not set
  r.start();
  r.run(1000);
  r.alarm.backupNetwork(true, "Fabrica");
  TEST_ASSERT_EQUAL(0, r.logged(CAM_EVENT_BACKUP_NETWORK));
  TEST_ASSERT_TRUE(r.outside.hubMessage.find("Fabrica") != std::string::npos);  // sent already
  r.run(5000);
  r.chip.wall = 1794000000;  // NTP answers, 5 s after it happened
  r.run(100);
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_BACKUP_NETWORK));
  const CamEvent& e = r.alarm.log().recent(0);
  TEST_ASSERT_TRUE(e.received >= 1794000000 - 6 && e.received <= 1794000000 - 4);
  TEST_ASSERT_EQUAL_STRING("Fabrica", e.text);
}

// The clock never comes: logged without a time once "hub started" stops waiting for it too.
static void the_hubs_early_events_are_logged_without_the_clock_in_the_end() {
  Rig r("cam_alarm_early_noclock");
  r.chip.wall = 1000;
  r.start();
  r.alarm.backupNetwork(true, "Fabrica");
  r.run(CAM_START_CLOCK_WAIT_MS + 100);
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_BACKUP_NETWORK));
}

// A start on another firmware says which, in the history and the notification, and what it ran before, each as its
// release and build, without the commit; and the notifications the restart lost.
static void a_start_on_another_firmware_says_which() {
  Rig before("cam_alarm_firmware");
  before.start();
  before.run(100);
  CamConfig cfg;
  cfg.startReason = "Firmware update";
  cfg.firmwareVersion = "v0.10.2-13-g249505b";
  cfg.firmwareBefore = "v0.10.2-12-gac73a15";
  cfg.firmwareChanged = true;
  cfg.notificationsLost = 2;
  Rig after(before, cfg);
  after.start();
  after.alarm.networkUp();
  after.run(100);
  const CamEvent& e = after.alarm.log().recent(0);
  TEST_ASSERT_EQUAL(CAM_EVENT_HUB_STARTED, e.kind);
  TEST_ASSERT_EQUAL_STRING("Firmware update: v0.10.2 build 13", e.text);
  const std::string& m = after.outside.hubMessage;
  TEST_ASSERT_TRUE(m.find("Why: Firmware update, now v0.10.2 build 13.") != std::string::npos);
  TEST_ASSERT_TRUE(m.find("\nIt ran v0.10.2 build 12 before.") != std::string::npos);
  TEST_ASSERT_TRUE(m.find("\n⚠️ 2 notifications waiting to be sent were lost") != std::string::npos);
  // Too long for the detail with why: the version alone, which is what changed.
  TEST_ASSERT_EQUAL_STRING("now v0.10.2-13-g249505b-modified", camStartDetail("Power on or reset button", "v0.10.2-13-g249505b-modified").c_str());
}

static void the_start_waits_for_the_clock_before_it_is_logged() {
  Rig r("cam_alarm_no_clock");
  r.chip.wall = 1000;  // not set
  r.start();
  r.alarm.networkUp();
  r.run(1000);
  TEST_ASSERT_EQUAL(0, r.logged(CAM_EVENT_HUB_STARTED));
  r.chip.wall = 1794000000;
  r.run(100);
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_HUB_STARTED));
  TEST_ASSERT_EQUAL(S2O_AGE_UNKNOWN, r.alarm.log().recent(0).offS);  // no earlier run left a time
}

static void a_battery_that_will_run_out_within_a_week_is_reported_once() {
  Rig r("cam_alarm_battery");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.start();
  for (uint8_t percent : {40, 34, 28, 22, 21}) {  // 6% a day
    r.report(DOOR, 1, false, 0, percent);
    r.chip.wall += 86400;
  }
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_BATTERY_RUNNING_OUT));
  TEST_ASSERT_EQUAL(1, r.outside.sent(CAM_EVENT_BATTERY_RUNNING_OUT));
  TEST_ASSERT_TRUE(r.table.nodeOf(r.id()).daysLeft >= 0 && r.table.nodeOf(r.id()).daysLeft < 7);
}

// A node that says its charging, every half hour for four days: the first two its panel charges it by day, the last
// two, sunny, it does not. Its days reach solar.txt, and the panel not charging is logged and sent once.
static void a_solar_panel_that_stops_charging_is_reported_once() {
  CamConfig start;
  start.espNowKey = "shared-key";
  Rig r("cam_alarm_solar", start);
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.chip.local = true;
  r.chip.wall = (r.chip.wall / 86400 + 1) * 86400;  // midnight
  const int32_t first = (int32_t)(r.chip.wall / 86400);
  CamWeather weather;  // four sunny days
  weather.set("37,-7.9", "http://127.0.0.1:9/");
  std::string json = "{\"daily\":{\"time\":[";
  for (int d = 0; d < 5; d++) json += std::string(d ? "," : "") + "\"" + camDateText(first + d) + "\"";
  json += "],\"shortwave_radiation_sum\":[12,12,12,12,12]}}";
  weather.started(0);
  TEST_ASSERT_TRUE(weather.finished(0, 200, json, r.chip.wall));
  r.alarm.setWeather(&weather);
  r.start();
  const std::string& key = r.cfg.espNowKey;
  S2oKey k = {(const uint8_t*)key.data(), key.size()};
  uint32_t counter = 0;
  int percent = 70;
  for (int half = 0; half < 4 * 48 + 2; half++) {
    int day = half / 48, minute = (half % 48) * 30;
    bool sun = minute >= 9 * 60 && minute < 16 * 60;
    uint8_t charge = sun && day < 2 ? S2O_CHARGE_ON : S2O_CHARGE_OFF;
    if (half % 4 == 0) percent += charge == S2O_CHARGE_ON ? 2 : -1;
    S2oReport rep;
    rep.counter = ++counter;
    rep.battery = (uint8_t)percent;
    uint8_t body[S2O_INFO_MAX];
    int n = s2oAddSignature(k, DOOR, body, s2oReportBody(rep, body));
    r.alarm.espNowReport(DOOR, body, n, -60);
    S2oInfo i;
    i.chip = S2O_CHIP_ESP32;
    s2oSetText(i.version, "v0.7.0");
    i.hasHardware = i.hasFresh = i.hasExtras = i.takesSolar = true;
    i.hardware.sensorPin = 2;
    i.hardware.batteryPin = 34;
    i.hardware.cell = S2O_CELL_LITHIUM;
    i.hardware.chargePin = 25;
    i.charge = charge;
    i.millivolts = 3900;
    n = s2oAddSignature(k, DOOR, body, s2oInfoBody(i, body));
    r.alarm.espNowReport(DOOR, body, n, -60);
    r.chip.wall += 1800;
  }
  TEST_ASSERT_EQUAL(1, r.logged(CAM_EVENT_NOT_CHARGING));
  TEST_ASSERT_EQUAL(1, r.outside.sent(CAM_EVENT_NOT_CHARGING));
  TEST_ASSERT_TRUE(r.table.nodeOf(r.id()).notCharging);
  std::string text;
  TEST_ASSERT_TRUE(r.storage.readFile("AA-BB-CC-DD-EE-01/solar.txt", text, 4096));
  std::vector<CamSolarDay> days;
  TEST_ASSERT_TRUE(camParseSolarLog(text, days));
  TEST_ASSERT_EQUAL(5, (int)days.size());
  TEST_ASSERT_EQUAL(first, days[0].day);
  TEST_ASSERT_EQUAL(7 * 60, days[0].chargeMin);  // 09:00 to 16:00
  TEST_ASSERT_EQUAL(0, days[2].chargeMin);
  CamSolarForecast f = r.alarm.solarForecast(r.id());
  TEST_ASSERT_EQUAL(4, f.learnt);
  TEST_ASSERT_EQUAL(2, f.missed);
  TEST_ASSERT_TRUE(f.usePerDayTenths > 0);
}

static void battery_readings_need_the_clock() {
  Rig r("cam_alarm_battery_no_clock");
  r.sensor("AA-BB-CC-DD-EE-01/1");
  r.chip.wall = 1000;
  r.start();
  r.report(DOOR, 1, false, 0, 50);
  TEST_ASSERT_FALSE(r.storage.exists("AA-BB-CC-DD-EE-01/battery.txt"));
}

// ---- CamSensorTable on its own: the folders it reads ----

static void the_table_reads_sensors_nodes_and_their_settings() {
  CamConfig cfg;
  CamStorage storage(emptyFolder("cam_table_read"));
  storage.makeDirs("AA-BB-CC-DD-EE-01/1");
  storage.makeDirs("AA-BB-CC-DD-EE-01/2");
  storage.writeFile("AA-BB-CC-DD-EE-01/1/sensor.txt", "name=Door\n", 10);
  storage.writeFile("AA-BB-CC-DD-EE-01/2/sensor.txt", "zone=interior\n", 14);
  storage.writeFile("AA-BB-CC-DD-EE-01/node.txt", "silent=600\n", 11);
  CamSensorTable table(cfg, storage);
  CamSensorTable::Changes c = table.rescan(1000);
  TEST_ASSERT_TRUE(c.readable);
  TEST_ASSERT_TRUE(c.listChanged);
  TEST_ASSERT_EQUAL(2, table.sensorCount());
  int door = table.findSlot(DOOR, 1), hall = table.findSlot(DOOR, 2);
  TEST_ASSERT_TRUE(door && hall && door != hall);
  TEST_ASSERT_TRUE(c.fresh[door - 1] && c.fresh[hall - 1]);
  TEST_ASSERT_EQUAL_STRING("Door", table.slotOf(door).name.c_str());
  TEST_ASSERT_TRUE(table.slotOf(hall).settings.interior);
  TEST_ASSERT_EQUAL(600000, table.silentMsFor(door));  // the node's own setting
  TEST_ASSERT_EQUAL(door, table.slotForPath("AA-BB-CC-DD-EE-01/1"));
  TEST_ASSERT_TRUE(table.findNode(DOOR) == door || table.findNode(DOOR) == hall);  // either of the node's sensors
  TEST_ASSERT_EQUAL_STRING("AA-BB-CC-DD-EE-01/1", table.slotName(door).c_str());
  CamSensorTable::Changes again = table.rescan(2000);  // nothing changed on storage
  TEST_ASSERT_FALSE(again.listChanged);
  TEST_ASSERT_FALSE(again.fresh[door - 1]);
}

static void the_table_reports_a_sensor_whose_folder_went() {
  CamConfig cfg;
  CamStorage storage(emptyFolder("cam_table_gone"));
  storage.makeDirs("AA-BB-CC-DD-EE-01/1");
  storage.makeDirs("AA-BB-CC-DD-EE-01/2");
  CamSensorTable table(cfg, storage);
  table.rescan(1000);
  int hall = table.findSlot(DOOR, 2);
  storage.removeTree("AA-BB-CC-DD-EE-01/2");
  CamSensorTable::Changes c = table.rescan(2000);
  TEST_ASSERT_TRUE(c.gone[hall - 1]);
  TEST_ASSERT_TRUE(c.listChanged);
  TEST_ASSERT_EQUAL(0, table.findSlot(DOOR, 2));
  TEST_ASSERT_EQUAL(1, table.sensorCount());
}

// A folder whose entries cannot be looked at, as when memory runs out, must not make the table forget its sensors:
// their alerts would be refused as from unknown senders.
static void the_table_keeps_its_sensors_when_a_folder_cannot_be_looked_at() {
  CamConfig cfg;
  CamStorage storage(emptyFolder("cam_table_stat"));
  storage.makeDirs("AA-BB-CC-DD-EE-01/1");
  storage.makeDirs("AA-BB-CC-DD-EE-01/2");
  CamSensorTable table(cfg, storage);
  table.rescan(1000);
  camStorageStatsFail = true;
  CamSensorTable::Changes c = table.rescan(2000);
  camStorageStatsFail = false;
  TEST_ASSERT_FALSE(c.readable);
  TEST_ASSERT_FALSE(c.listChanged);
  TEST_ASSERT_EQUAL(2, table.sensorCount());
  TEST_ASSERT_TRUE(table.findSlot(DOOR, 1) && table.findSlot(DOOR, 2));
}

static void the_table_refuses_a_sensor_beyond_the_limit() {
  CamConfig cfg;
  CamStorage storage(emptyFolder("cam_table_full"));
  for (int i = 1; i <= CAM_MAX_SENSORS; i++) storage.makeDirs("AA-BB-CC-DD-EE-01/" + std::to_string(i));
  CamSensorTable table(cfg, storage);
  table.rescan(1000);
  TEST_ASSERT_EQUAL(CAM_MAX_SENSORS, table.sensorCount());
  TEST_ASSERT_FALSE(table.sensorFits("02-00-00-00-00-99/1"));            // a new one
  TEST_ASSERT_TRUE(table.sensorFits("AA-BB-CC-DD-EE-01/1/sensor.txt"));  // within one already there
  TEST_ASSERT_TRUE(table.sensorFits("plan.json"));                       // not a sensor's at all
}

// Each number seals one message for good, so they go on from where the last start left off: the start reserved a block
// from there, and the next block is reserved in flash before its first number is used, never after.
static void sealed_message_numbers_never_repeat_and_are_reserved_ahead() {
  CamConfig cfg;
  cfg.sealStart = 0xFFFF0000u;  // near the top, so the numbers also wrap round on the way
  Rig r("cam_alarm_seal", cfg);
  uint32_t expect = cfg.sealStart, n = 0;
  for (uint32_t i = 0; i < CAM_SEAL_BLOCK; i++) {  // the block this start reserved: nothing more to reserve
    if (!r.alarm.testTakeSeal(n) || n != expect++) TEST_FAIL_MESSAGE("a number out of turn");
  }
  TEST_ASSERT_EQUAL(0, (int)r.store.reserved.size());
  TEST_ASSERT_TRUE(r.alarm.testTakeSeal(n));
  TEST_ASSERT_EQUAL_UINT32(cfg.sealStart + CAM_SEAL_BLOCK, n);  // the next block's first
  TEST_ASSERT_EQUAL(1, (int)r.store.reserved.size());           // reserved before it was used
  TEST_ASSERT_EQUAL_UINT32(cfg.sealStart + 2 * CAM_SEAL_BLOCK, r.store.reserved[0]);
}

// A block flash will not save gives no numbers: messages go signed until a save works, and the numbers then go on from
// where they stopped, never from a block the flash does not hold as reserved.
static void no_sealed_message_without_a_number_saved_as_reserved() {
  CamConfig cfg;
  cfg.sealStart = 1000;
  cfg.sealStartKept = false;  // the start could not save its block
  Rig r("cam_alarm_seal_unsaved", cfg);
  uint32_t n = 0;
  r.store.saves = false;
  TEST_ASSERT_FALSE(r.alarm.testTakeSeal(n));
  TEST_ASSERT_FALSE(r.alarm.testTakeSeal(n));
  r.store.saves = true;
  TEST_ASSERT_TRUE(r.alarm.testTakeSeal(n));
  TEST_ASSERT_EQUAL_UINT32(1000, n);
  TEST_ASSERT_EQUAL_UINT32(1000 + CAM_SEAL_BLOCK, r.store.reserved.back());
  for (uint32_t i = 1; i < CAM_SEAL_BLOCK; i++) r.alarm.testTakeSeal(n);  // to the end of that block
  r.store.saves = false;
  TEST_ASSERT_FALSE(r.alarm.testTakeSeal(n));  // the next block not saved: no number past the last saved
}

// The status LEDs: green says armed, red says not protecting, or a sensor firing now; never green while not protecting.
static void the_status_leds_say_what_the_hub_is_doing() {
  CamLedState s;
  s.online = s.nvrSet = s.nvrListening = true;
  s.mode = CAM_ARMED_AWAY;
  auto lit = [&](uint32_t ms, bool green, bool red) {
    CamLeds l = camStatusLeds(s, ms);
    return l.green == green && l.red == red;
  };
  TEST_ASSERT_TRUE(lit(0, true, false) && lit(1500, true, false));  // armed away, protecting: green steady
  s.mode = CAM_ARMED_HOME;
  TEST_ASSERT_TRUE(lit(500, true, false) && lit(1500, false, false));  // armed home: green blinks
  s.mode = CAM_DISARMED;
  TEST_ASSERT_TRUE(lit(50, true, false) && lit(1500, false, false));  // disarmed: a short green flash
  s.problems = true;
  TEST_ASSERT_TRUE(lit(50, true, true) && lit(1500, false, false));  // a sensor problem: a short red flash too
  s.problems = false;
  s.mode = CAM_ARMED_AWAY;
  s.nvrListening = false;
  TEST_ASSERT_TRUE(lit(0, false, true) && lit(1500, false, true));  // the NVR not listening: red steady, no green
  s.nvrListening = true;
  s.nvrSet = false;
  TEST_ASSERT_TRUE(lit(0, false, true));  // no NVR at all: the same
  s.nvrSet = true;
  s.online = false;
  TEST_ASSERT_TRUE(lit(0, false, true));  // off Wi-Fi: the same
  s.setupOpen = true;
  TEST_ASSERT_TRUE(lit(100, false, true) && lit(600, false, false));  // the setup network open: red blinks
  s.online = true;
  s.setupOpen = false;
  s.firing = true;
  TEST_ASSERT_TRUE(lit(50, true, true) && lit(200, true, false));  // a sensor firing: red flashes fast, still armed
}

// The LEDs go only on pins the board can spare; one saved for another board, or both on one pin, is left out.
static void the_status_leds_go_only_on_pins_the_board_can_spare() {
  TEST_ASSERT_TRUE(camLedPinAllowed("esp32s3", 4) && camLedPinAllowed("esp32s3", 21) && camLedPinAllowed("esp32s3", 42));
  for (int pin : {0, 3, 19, 20, 26, 30, 33, 37, 43, 45, 46})
    TEST_ASSERT_FALSE(camLedPinAllowed("esp32s3", pin));                            // start, USB, flash, octal PSRAM, serial
  TEST_ASSERT_FALSE(camLedPinAllowed("", 4) || camLedPinAllowed("esp32_16mb", 4));  // a board not known: none
  CamLedPins p;
  p.green = 4;
  p.red = 4;
  CamLedPins c = camLedPinsChecked("esp32s3", p);
  TEST_ASSERT_TRUE(c.green == 4 && c.red == -1);
  p.green = 30;  // the flash's
  p.red = 5;
  c = camLedPinsChecked("esp32s3", p);
  TEST_ASSERT_TRUE(c.green == -1 && c.red == 5);
  TEST_ASSERT_TRUE(camLedPinsChecked("esp32s3", CamLedPins()).green == -1);  // none unless set
  // An RGB LED: also on 47 and 48, where boards put theirs, which the plain LEDs are not offered.
  TEST_ASSERT_TRUE(camRgbPinAllowed("esp32s3", 48) && camRgbPinAllowed("esp32s3", 47) && camRgbPinAllowed("esp32s3", 38));
  TEST_ASSERT_FALSE(camLedPinAllowed("esp32s3", 48) || camRgbPinAllowed("esp32s3", 35));
  p = CamLedPins();
  p.green = 4;
  p.rgb = 4;
  TEST_ASSERT_EQUAL(-1, camLedPinsChecked("esp32s3", p).rgb);
  p.rgb = 48;
  TEST_ASSERT_EQUAL(48, camLedPinsChecked("esp32s3", p).rgb);
  TEST_ASSERT_EQUAL(-1, camLedPinsChecked("", p).rgb);
}

// The RGB LED shows red while red is lit, otherwise green, dim; blue only in its test.
static void the_rgb_led_shows_red_over_green() {
  CamLeds l;
  TEST_ASSERT_TRUE(camRgbFor(l) == CamRgb());
  l.green = true;
  CamRgb c = camRgbFor(l);
  TEST_ASSERT_TRUE(c.g > 0 && c.g < 128 && c.r == 0 && c.b == 0);
  l.red = true;
  c = camRgbFor(l);
  TEST_ASSERT_TRUE(c.r > 0 && c.g == 0);
  l = CamLeds();
  l.blue = true;
  TEST_ASSERT_TRUE(camRgbFor(l).b > 0);
}

void runAlarmTests() {
  RUN_TEST(the_status_leds_go_only_on_pins_the_board_can_spare);
  RUN_TEST(the_rgb_led_shows_red_over_green);
  RUN_TEST(the_status_leds_say_what_the_hub_is_doing);
  RUN_TEST(sealed_message_numbers_never_repeat_and_are_reserved_ahead);
  RUN_TEST(no_sealed_message_without_a_number_saved_as_reserved);
  RUN_TEST(an_alert_from_a_known_sensor_is_raised_logged_and_sent);
  RUN_TEST(an_alert_lasts_its_hold_even_when_the_sensor_clears_at_once);
  RUN_TEST(disarmed_an_alert_is_logged_but_not_raised);
  RUN_TEST(armed_home_holds_back_interior_sensors_only);
  RUN_TEST(a_report_of_something_before_the_disarm_still_counts);
  RUN_TEST(a_timed_disarm_arms_away_again_by_itself);
  RUN_TEST(an_alert_the_nvr_missed_is_logged_and_replayed_once_it_listens);
  RUN_TEST(an_alert_never_shown_to_a_listening_nvr_is_missed);
  RUN_TEST(a_pilot_the_firmware_broke_holds_it_from_the_others);
  RUN_TEST(how_a_node_update_ended_is_logged);
  RUN_TEST(signal_hours_lost_alerts_and_long_range);
  RUN_TEST(a_signal_drop_against_its_own_week_is_sent_once);
  RUN_TEST(a_late_report_plays_as_a_past_event_of_its_own);
  RUN_TEST(a_live_alert_pauses_a_past_event_which_plays_in_full_afterwards);
  RUN_TEST(the_alarm_is_busy_while_an_alert_is_on);
  RUN_TEST(an_http_report_does_not_keep_a_paired_node_alive);
  RUN_TEST(a_damaged_pairing_file_keeps_the_key_and_a_deleted_one_unpairs);
  RUN_TEST(only_a_correctly_signed_stranger_is_listed);
  RUN_TEST(a_sensor_never_heard_is_reported_silent_once);
  RUN_TEST(silence_counts_from_the_last_report_through_restarts);
  RUN_TEST(a_silent_sensor_can_raise_the_alarm_when_asked_to);
  RUN_TEST(a_sensor_firing_too_often_is_reported_once);
  RUN_TEST(a_test_alert_takes_the_whole_path_even_disarmed);
  RUN_TEST(an_alert_waiting_for_the_nvr_is_replayed_after_a_restart);
  RUN_TEST(a_deleted_sensor_is_unknown_after_the_table_is_read_again);
  RUN_TEST(a_timed_disarm_that_ends_while_the_hub_is_off_is_over_at_the_start);
  RUN_TEST(the_start_is_logged_with_how_long_the_hub_was_off);
  RUN_TEST(the_start_waits_for_the_clock_before_it_is_logged);
  RUN_TEST(a_start_on_another_firmware_says_which);
  RUN_TEST(the_hubs_early_events_wait_for_the_clock);
  RUN_TEST(the_hubs_early_events_are_logged_without_the_clock_in_the_end);
  RUN_TEST(the_nvr_listening_again_after_a_restart_is_logged);
  RUN_TEST(a_battery_that_will_run_out_within_a_week_is_reported_once);
  RUN_TEST(a_solar_panel_that_stops_charging_is_reported_once);
  RUN_TEST(battery_readings_need_the_clock);
  RUN_TEST(the_table_reads_sensors_nodes_and_their_settings);
  RUN_TEST(the_table_reports_a_sensor_whose_folder_went);
  RUN_TEST(the_table_keeps_its_sensors_when_a_folder_cannot_be_looked_at);
  RUN_TEST(the_table_refuses_a_sensor_beyond_the_limit);
}
