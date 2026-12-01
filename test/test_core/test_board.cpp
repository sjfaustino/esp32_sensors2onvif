// The board's own decisions, from cam_board_rules.h: which Wi-Fi network to try and when the setup network opens, its
// password, what is kept through a restart, and the clock's time zone and restart minute. Each is what keeps the hub
// on its network or says why it restarted, and runs only on the board, so it is checked here.
#include "tests.h"
#include "cam_board_rules.h"
#include "cam_net.h"
#include "cam_timing.h"

namespace {

// A hub off its network with both networks saved, its first try at the main one made at the start.
struct Wifi {
  CamWifiPlan plan;
  CamWifiPlan::Pass p;
  Wifi() {
    p.now = 1000;
    p.haveMain = p.haveBackup = true;
    plan.triedFromStart(p.now);
  }
  int at(uint32_t now) {
    p.now = now;
    int act = plan.step(p);
    p.justLost = false;
    if (act & CamWifiPlan::OPEN_SETUP) p.setupOpen = true;
    if (act & CamWifiPlan::CLOSE_SETUP) p.setupOpen = false;
    return act;
  }
};

}  // namespace

static void the_hub_tries_the_main_network_then_the_backup_then_opens_the_setup_network() {
  Wifi w;
  TEST_ASSERT_EQUAL(0, w.at(1000 + CAM_WIFI_TRY_MS));  // still giving the main network its time
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_BACKUP, w.at(1001 + CAM_WIFI_TRY_MS));
  TEST_ASSERT_EQUAL(1, w.plan.trying());
  uint32_t later = 1002 + 2 * CAM_WIFI_TRY_MS;
  TEST_ASSERT_EQUAL(CamWifiPlan::OPEN_SETUP | CamWifiPlan::TRY_MAIN, w.at(later));  // neither worked
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_BACKUP, w.at(later + CAM_WIFI_TRY_MS + 1));    // and round again, the setup network staying open
  TEST_ASSERT_TRUE(w.p.setupOpen);
}

// The main network is where the hub was set up to be, as with the NVR: a moment's outage that put the hub on the backup
// must not keep it there. It looks for the main network now and then, without leaving the backup, and goes back once
// it is seen; a main network that is seen but will not take the hub doubles the wait, up to half an hour.
static void the_hub_goes_back_to_its_main_network_once_it_is_seen() {
  Wifi w;
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_BACKUP, w.at(1001 + CAM_WIFI_TRY_MS));
  uint32_t t = 2000 + CAM_WIFI_TRY_MS;
  w.p.connected = true;  // on the backup, which stays the backup
  TEST_ASSERT_EQUAL(0, w.at(t));
  TEST_ASSERT_EQUAL(1, w.plan.trying());
  TEST_ASSERT_EQUAL(0, w.at(t + CAM_WIFI_BACK_FIRST_MS - 1));
  TEST_ASSERT_EQUAL(CamWifiPlan::SCAN, w.at(t += CAM_WIFI_BACK_FIRST_MS));
  TEST_ASSERT_EQUAL(0, w.at(t += 1000));  // the scan still running
  w.p.scanDone = true;
  TEST_ASSERT_EQUAL(0, w.at(t += 1000));  // done, without the main network: the backup stays
  w.p.scanDone = false;
  TEST_ASSERT_EQUAL(CamWifiPlan::SCAN, w.at(t += CAM_WIFI_BACK_FIRST_MS));  // looked for again
  w.p.scanDone = w.p.mainSeen = true;
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_MAIN, w.at(t += 1000));  // seen: tried
  TEST_ASSERT_EQUAL(0, w.plan.trying());
  // It would not take the hub: the backup again after the try's time, and twice as long before the next look.
  w.p.connected = false;
  w.p.scanDone = w.p.mainSeen = false;
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_BACKUP, w.at(t += CAM_WIFI_TRY_MS + 1));
  w.p.connected = true;
  TEST_ASSERT_EQUAL(0, w.at(t += 1000));
  TEST_ASSERT_EQUAL(0, w.at(t + 2 * CAM_WIFI_BACK_FIRST_MS - 1));
  TEST_ASSERT_EQUAL(CamWifiPlan::SCAN, w.at(t += 2 * CAM_WIFI_BACK_FIRST_MS));
  w.p.scanDone = w.p.mainSeen = true;
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_MAIN, w.at(t += 1000));
  TEST_ASSERT_EQUAL(0, w.at(t += 1000));  // joined the main network: back for good
  TEST_ASSERT_EQUAL(0, w.plan.trying());
}

// A router that turns the hub away for a moment, as after a restart, gets it back soon, a few times, before the backup.
static void a_network_that_says_come_back_is_tried_again_first() {
  Wifi w;
  w.p.turnedAway = true;
  TEST_ASSERT_EQUAL(0, w.at(1000 + CAM_WIFI_SAME_AFTER_MS - 1));
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_MAIN, w.at(1000 + CAM_WIFI_SAME_AFTER_MS));
  TEST_ASSERT_EQUAL(0, w.plan.trying());
  uint32_t t = 1000 + CAM_WIFI_SAME_AFTER_MS;
  for (int i = 1; i < CAM_WIFI_SAME_TRIES; i++) TEST_ASSERT_EQUAL(CamWifiPlan::TRY_MAIN, w.at(t += CAM_WIFI_SAME_AFTER_MS));
  TEST_ASSERT_EQUAL(0, w.at(t += CAM_WIFI_SAME_AFTER_MS));  // tried enough: it waits out its time as any try
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_BACKUP, w.at(t - CAM_WIFI_SAME_AFTER_MS + CAM_WIFI_TRY_MS + 1));
  TEST_ASSERT_EQUAL(1, w.plan.trying());
  w.p.turnedAway = false;
  w.p.connected = true;
  w.at(t + 2 * CAM_WIFI_TRY_MS);
  w.p.connected = false;
  w.p.justLost = true;
  w.p.turnedAway = true;
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_MAIN, w.at(t + 2 * CAM_WIFI_TRY_MS + 10));  // a new loss: its own tries again
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_MAIN, w.at(t + 2 * CAM_WIFI_TRY_MS + 10 + CAM_WIFI_SAME_AFTER_MS));
}

// An NTP reading is taken while the clock is not set, and when told to trust it; otherwise only near the clock.
static void a_far_ntp_reading_is_refused_once_the_clock_is_set() {
  const int64_t set = 1790000000;
  TEST_ASSERT_TRUE(camNtpTaken(5, set, false));  // not set yet: anything
  TEST_ASSERT_TRUE(camNtpTaken(set, set + CAM_NTP_MOST_STEP_S, false));
  TEST_ASSERT_TRUE(camNtpTaken(set, set - 2, false));
  TEST_ASSERT_FALSE(camNtpTaken(set, set + CAM_NTP_MOST_STEP_S + 1, false));
  TEST_ASSERT_FALSE(camNtpTaken(set, set - 3 * 3600, false));
  TEST_ASSERT_TRUE(camNtpTaken(set, set - 3 * 3600, true));  // after the Time page saved NTP
  // After a start, the clock not set yet: never before the last time the hub knew it was running, as after a power cut
  // someone may answer the hub's NTP to move its quiet hours. Later than that, any time, as how long it was off is not known.
  TEST_ASSERT_FALSE(camNtpTaken(5, set - CAM_NTP_MOST_STEP_S - 1, false, set));
  TEST_ASSERT_TRUE(camNtpTaken(5, set - CAM_NTP_MOST_STEP_S, false, set));
  TEST_ASSERT_TRUE(camNtpTaken(5, set + 30 * 86400, false, set));
  TEST_ASSERT_TRUE(camNtpTaken(5, set - 86400, true, set));  // the Time page saved NTP, so it is taken
  TEST_ASSERT_TRUE(camNtpTaken(5, set - 86400, false, 0));   // the last time not known
}

// Joining the backup closes the setup network, and the backup stays the backup: an older firmware made it the main
// network, so one outage of the main network kept the hub away from it for good.
static void the_backup_that_joins_stays_the_backup_and_the_setup_network_closes() {
  Wifi w;
  w.at(1001 + CAM_WIFI_TRY_MS);  // trying the backup
  w.p.setupOpen = true;
  w.p.connected = true;
  TEST_ASSERT_EQUAL(CamWifiPlan::CLOSE_SETUP, w.at(2000 + CAM_WIFI_TRY_MS));
  w.p.setupOpen = false;
  TEST_ASSERT_EQUAL(1, w.plan.trying());
  TEST_ASSERT_EQUAL(0, w.at(3000 + CAM_WIFI_TRY_MS));  // once
}

static void a_hub_with_no_network_saved_opens_the_setup_network_and_tries_nothing() {
  Wifi w;
  w.p.haveMain = w.p.haveBackup = false;
  TEST_ASSERT_EQUAL(CamWifiPlan::OPEN_SETUP, w.at(2000));
  TEST_ASSERT_EQUAL(0, w.at(5 * CAM_WIFI_TRY_MS));
}

static void someone_on_the_setup_network_stops_the_tries_until_they_leave() {
  Wifi w;
  w.p.setupOpen = true;
  w.p.setupStations = 1;
  TEST_ASSERT_EQUAL(CamWifiPlan::STOP_TRYING, w.at(2000));  // the radio leaves the network it was trying, once
  TEST_ASSERT_TRUE(w.plan.guest());
  TEST_ASSERT_EQUAL(0, w.at(10 * CAM_WIFI_TRY_MS));  // no tries while they are there, however long
  w.p.setupStations = 0;
  TEST_ASSERT_FALSE(w.at(10 * CAM_WIFI_TRY_MS + 1) & CamWifiPlan::STOP_TRYING);
  TEST_ASSERT_FALSE(w.plan.guest());
  TEST_ASSERT_TRUE(w.at(12 * CAM_WIFI_TRY_MS) & (CamWifiPlan::TRY_MAIN | CamWifiPlan::TRY_BACKUP));  // and the tries go on
}

static void a_lost_connection_tries_the_main_network_at_once() {
  Wifi w;
  w.p.connected = true;
  w.at(1500);
  w.p.connected = false;
  w.p.justLost = true;
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_MAIN, w.at(1600));
  TEST_ASSERT_EQUAL(0, w.at(1600 + CAM_WIFI_TRY_MS));  // its time counts from then
}

static void the_setup_network_password_is_the_compiled_one_or_the_hub_password_or_none() {
  std::string out;
  TEST_ASSERT_EQUAL(CAM_SETUP_LOCKED, camSetupKey("compiled1", "hub-password", out));
  TEST_ASSERT_EQUAL_STRING("compiled1", out.c_str());
  TEST_ASSERT_EQUAL(CAM_SETUP_LOCKED, camSetupKey("", "hub-password", out));
  TEST_ASSERT_EQUAL_STRING("hub-password", out.c_str());
  TEST_ASSERT_EQUAL(CAM_SETUP_LOCKED, camSetupKey("short", "hub-password", out));  // a compiled one too short is not used
  TEST_ASSERT_EQUAL(CAM_SETUP_OPEN, camSetupKey("", "", out));                     // a blank hub
  TEST_ASSERT_EQUAL(CAM_SETUP_OFF, camSetupKey("", "seven77", out));               // never open for a hub that has a password
}

// A blank hub's open setup network only after its button, for a while, and while someone is on it; others as ever.
static void a_blank_hubs_open_setup_network_waits_for_its_button() {
  CamSetupButton b;
  TEST_ASSERT_FALSE(camSetupMayOpen(CAM_SETUP_OPEN, b, 1000, 0));  // not pressed
  TEST_ASSERT_TRUE(camSetupMayOpen(CAM_SETUP_LOCKED, b, 1000, 0));
  TEST_ASSERT_FALSE(camSetupMayOpen(CAM_SETUP_OFF, b, 1000, 0));
  b.pressed = true;
  b.pressedAt = 0xFFFFF000u;  // pressed just before the millisecond clock wraps
  TEST_ASSERT_TRUE(camSetupMayOpen(CAM_SETUP_OPEN, b, 0x1000, 0));
  TEST_ASSERT_TRUE(camSetupMayOpen(CAM_SETUP_OPEN, b, 0xFFFFF000u + CAM_OPEN_SETUP_MS - 1, 0));
  TEST_ASSERT_FALSE(camSetupMayOpen(CAM_SETUP_OPEN, b, 0xFFFFF000u + CAM_OPEN_SETUP_MS, 0));  // its time is up
  TEST_ASSERT_TRUE(camSetupMayOpen(CAM_SETUP_OPEN, b, 0xFFFFF000u + CAM_OPEN_SETUP_MS, 1));   // but not while someone is on it
  CamSetupButton none;
  none.fitted = false;
  TEST_ASSERT_TRUE(camSetupMayOpen(CAM_SETUP_OPEN, none, 1000, 0));  // a board without one opens it as ever
}

static void what_is_kept_through_a_restart_reads_back_only_when_this_layout_wrote_it() {
  CamKept k;
  memset(&k, 0xA5, sizeof(k));  // what a power cut leaves
  TEST_ASSERT_EQUAL(RESTART_UNKNOWN, camReadKept(k, true));
  TEST_ASSERT_FALSE(camUpdateNeedsNvr(k));
  camKeepCause(k, RESTART_FIRMWARE);
  camKeepUpdate(k, true);
  TEST_ASSERT_EQUAL(RESTART_FIRMWARE, camReadKept(k, true));  // the next start
  TEST_ASSERT_TRUE(camUpdateNeedsNvr(k));                     // the update still to prove itself
  TEST_ASSERT_EQUAL(RESTART_UNKNOWN, camReadKept(k, true));   // read once: a restart that writes no cause is not this one
  camForgetUpdate(k);
  TEST_ASSERT_FALSE(camUpdateNeedsNvr(k));
  camKeepCause(k, RESTART_BUTTON);
  TEST_ASSERT_EQUAL(RESTART_UNKNOWN, camReadKept(k, false));  // a crash or power cut after it: not the hub's own restart
  camKeepCause(k, 999);
  TEST_ASSERT_EQUAL(RESTART_UNKNOWN, camReadKept(k, true));  // a cause this firmware does not know
  k.mark = 0x12345678;                                       // another layout's, kept by the firmware before
  k.updateMark = CAM_UPDATE_MARK;
  k.needNvr = 1;
  camReadKept(k, true);
  TEST_ASSERT_FALSE(camUpdateNeedsNvr(k));
  // The notifications waiting when the hub stopped, from any restart the memory survives, read once.
  uint32_t lost = 99;
  k.notificationsWaiting = 3;
  camReadKept(k, false, &lost);  // a watchdog's or a crash's restart, not the hub's own: they are still lost
  TEST_ASSERT_EQUAL_UINT32(3, lost);
  camReadKept(k, true, &lost);
  TEST_ASSERT_EQUAL_UINT32(0, lost);
  memset(&k, 0xA5, sizeof(k));  // a power cut: nothing to tell
  camReadKept(k, true, &lost);
  TEST_ASSERT_EQUAL_UINT32(0, lost);
  // The layout before this one, written by the firmware before an update: its start read as this one's, so the update
  // keeps why the hub restarted and the proof it owes, as it did not when the layout changed on 2026-12-01.
  memset(&k, 0, sizeof(k));
  k.mark = CAM_KEPT_MARK_V1;
  k.cause = RESTART_FIRMWARE;
  k.updateMark = CAM_UPDATE_MARK;
  k.needNvr = 1;
  k.notificationsWaiting = 0xA5A5A5A5;  // not written by that layout
  TEST_ASSERT_EQUAL(RESTART_FIRMWARE, camReadKept(k, true, &lost));
  TEST_ASSERT_TRUE(camUpdateNeedsNvr(k));
  TEST_ASSERT_EQUAL_UINT32(0, lost);
  TEST_ASSERT_EQUAL_UINT32(CAM_KEPT_MARK, k.mark);  // left in this layout
  // A software restart that left no cause, onto another firmware, is an update: planned.
  TEST_ASSERT_EQUAL(RESTART_FIRMWARE, camStartCause(RESTART_UNKNOWN, true, true));
  TEST_ASSERT_EQUAL(RESTART_UNKNOWN, camStartCause(RESTART_UNKNOWN, true, false));
  TEST_ASSERT_EQUAL(RESTART_UNKNOWN, camStartCause(RESTART_UNKNOWN, false, true));  // a power cut, then a cable flash
  TEST_ASSERT_EQUAL(RESTART_BUTTON, camStartCause(RESTART_BUTTON, true, true));
  TEST_ASSERT_TRUE(camStartPlanned(true, camStartCause(RESTART_UNKNOWN, true, true)));
}

static void a_start_is_planned_only_after_the_hubs_own_restarts_that_someone_asked_for() {
  TEST_ASSERT_TRUE(camStartPlanned(true, RESTART_FIRMWARE));
  TEST_ASSERT_TRUE(camStartPlanned(true, RESTART_BUTTON));
  TEST_ASSERT_FALSE(camStartPlanned(false, RESTART_FIRMWARE));  // a crash after it
  TEST_ASSERT_FALSE(camStartPlanned(true, RESTART_WIFI_LOST));  // one of its restarts for a fault
  TEST_ASSERT_FALSE(camStartPlanned(true, RESTART_UNKNOWN));
  TEST_ASSERT_EQUAL_STRING("Firmware update", camRestartText(RESTART_FIRMWARE));
  TEST_ASSERT_EQUAL_STRING("Software restart", camRestartText(999));
}

static void the_time_zone_is_written_as_posix_wants_it() {
  TEST_ASSERT_EQUAL_STRING("<+0000>-0:00", camPosixTz(0, 0).c_str());
  TEST_ASSERT_EQUAL_STRING("<+0000>-0:00<+0100>,M3.5.0/1,M10.5.0/2", camPosixTz(0, 1).c_str());     // Lisbon, London
  TEST_ASSERT_EQUAL_STRING("<+0100>-1:00<+0200>,M3.5.0/2,M10.5.0/3", camPosixTz(60, 1).c_str());    // Paris, Berlin
  TEST_ASSERT_EQUAL_STRING("<-0500>+5:00<-0400>,M3.2.0/2,M11.1.0/2", camPosixTz(-300, 2).c_str());  // New York
  TEST_ASSERT_EQUAL_STRING("<+0530>-5:30", camPosixTz(330, 0).c_str());                             // India
}

static void the_scheduled_restart_minute_is_its_day_and_minute_with_the_clock_set() {
  CamSchedule s;
  s.on = true;
  s.day = 3;
  s.minute = 240;
  TEST_ASSERT_TRUE(camScheduledMinute(s, 3, 240));
  TEST_ASSERT_FALSE(camScheduledMinute(s, 4, 240));
  TEST_ASSERT_FALSE(camScheduledMinute(s, 3, 241));
  TEST_ASSERT_FALSE(camScheduledMinute(s, -1, -1));  // a clock not set
  s.day = -1;
  TEST_ASSERT_TRUE(camScheduledMinute(s, 0, 240));  // every day
  s.on = false;
  TEST_ASSERT_FALSE(camScheduledMinute(s, 0, 240));
}

// ---- the NVR's network ----

static void an_address_is_on_a_network_by_its_mask() {
  const uint32_t mask = inet_addr("255.255.255.0");
  TEST_ASSERT_TRUE(camSameNetwork(inet_addr("192.168.8.192"), mask, inet_addr("192.168.8.230")));
  TEST_ASSERT_FALSE(camSameNetwork(inet_addr("192.168.1.236"), mask, inet_addr("192.168.8.230")));
  TEST_ASSERT_TRUE(camSameNetwork(inet_addr("10.1.2.3"), inet_addr("255.0.0.0"), inet_addr("10.200.0.1")));
  TEST_ASSERT_FALSE(camSameNetwork(0, mask, inet_addr("192.168.8.230")));  // no address: on no network
  TEST_ASSERT_FALSE(camSameNetwork(inet_addr("192.168.8.192"), mask, 0));
}

namespace {
const uint32_t NVR = 0xE608A8C0, OTHER_NVR = 0x0A01A8C0;  // two NVR addresses, as the board has them
// The hub joined to its main network, where the NVR's address is not, and the NVR not listening.
struct NvrAway : Wifi {
  uint32_t t = 2000;
  NvrAway() {
    p.connected = true;
    p.nvrAddress = NVR;
    p.nvrElsewhere = true;
    at(t);
  }
};
}  // namespace

// The NVR's address on the backup, not the main network, as when the networks were saved the wrong way round: the hub
// looks for the backup once the NVR has not listened for a while, moves there, and makes it the main network, saved, so
// it is where the hub goes first after every start and outage.
static void the_hub_makes_the_network_the_nvr_is_on_its_main_one() {
  NvrAway w;
  TEST_ASSERT_EQUAL(0, w.at(w.t + CAM_WIFI_NVR_AWAY_MS - 1));
  TEST_ASSERT_EQUAL(CamWifiPlan::SCAN, w.at(w.t += CAM_WIFI_NVR_AWAY_MS));
  TEST_ASSERT_EQUAL(0, w.at(w.t += 1000));  // the scan still running
  w.p.scanDone = w.p.backupSeen = true;
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_BACKUP, w.at(w.t += 1000));
  TEST_ASSERT_TRUE(w.plan.seekingNvr());
  w.p.connected = false;  // leaving the main network for it is not losing it: the try goes on
  w.p.justLost = true;
  w.p.scanDone = w.p.backupSeen = false;
  TEST_ASSERT_EQUAL(0, w.at(w.t += 100));
  w.p.connected = true;
  w.p.nvrElsewhere = false;  // the NVR's address is on the backup
  TEST_ASSERT_EQUAL(CamWifiPlan::SWAP, w.at(w.t += 5000));
  w.plan.networksSwapped();  // as the board does once it saved them
  TEST_ASSERT_EQUAL(0, w.plan.trying());
  TEST_ASSERT_FALSE(w.plan.seekingNvr());
  TEST_ASSERT_EQUAL(0, w.at(w.t += 1000));                   // once
  TEST_ASSERT_EQUAL(0, w.at(w.t += CAM_WIFI_BACK_MOST_MS));  // on the main network, with the NVR: nothing looked for
  TEST_ASSERT_EQUAL(0, w.at(w.t += CAM_WIFI_BACK_MOST_MS));
  // Lost, its new main network is tried first.
  w.p.connected = false;
  w.p.justLost = true;
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_MAIN, w.at(w.t += 1000));
}

// Only a backup gone to for the NVR is made the main network: one joined in an outage of the main network stays the
// backup, as an older firmware made a backup the main network after one outage, and kept the hub away from it for good.
static void a_backup_joined_in_an_outage_is_not_made_the_main_network() {
  Wifi w;
  w.p.nvrAddress = NVR;
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_BACKUP, w.at(1001 + CAM_WIFI_TRY_MS));
  w.p.connected = true;  // the backup, where the NVR's address is
  TEST_ASSERT_EQUAL(0, w.at(2000 + CAM_WIFI_TRY_MS));
  TEST_ASSERT_EQUAL(1, w.plan.trying());
  TEST_ASSERT_EQUAL(CamWifiPlan::SCAN, w.at(2000 + CAM_WIFI_TRY_MS + CAM_WIFI_BACK_FIRST_MS));  // the main looked for, as ever
}

// An NVR that listens across a router, its address on another network, keeps the hub where it is.
static void an_nvr_that_listens_from_another_network_keeps_the_hub_where_it_is() {
  NvrAway w;
  w.p.nvrListening = true;
  for (int i = 1; i <= 4; i++) TEST_ASSERT_EQUAL(0, w.at(w.t + i * CAM_WIFI_BACK_MOST_MS));
}

// An NVR across a router that listened, then went off: it was reachable from here, so the hub does not leave to look
// for it elsewhere, which would move it off its network and its nodes' channel for nothing.
static void an_nvr_that_listened_here_and_went_off_is_not_looked_for_elsewhere() {
  NvrAway w;
  w.p.nvrListening = true;
  TEST_ASSERT_EQUAL(0, w.at(w.t += 1000));
  w.p.nvrListening = false;  // switched off
  for (int i = 1; i <= 4; i++) TEST_ASSERT_EQUAL(0, w.at(w.t + i * CAM_WIFI_BACK_MOST_MS));
  w.p.nvrAddress = 0;  // its address cleared: what was learnt of it goes too
  TEST_ASSERT_EQUAL(0, w.at(w.t += 5 * CAM_WIFI_BACK_MOST_MS));
  w.p.nvrAddress = NVR;
  TEST_ASSERT_EQUAL(0, w.at(w.t += 1000));
  TEST_ASSERT_EQUAL(CamWifiPlan::SCAN, w.at(w.t += CAM_WIFI_NVR_AWAY_MS));
}

// Another NVR address is another NVR, or the same one moved: what the hub learnt of the last does not hold, as that it
// listened from here and so is across a router, which would keep the hub from looking for the new one elsewhere.
static void another_nvr_address_forgets_what_was_learnt_of_the_last() {
  NvrAway w;
  w.p.nvrListening = true;
  TEST_ASSERT_EQUAL(0, w.at(w.t += 1000));
  w.p.nvrListening = false;
  w.p.nvrAddress = OTHER_NVR;  // the NVR replaced, on the other network
  TEST_ASSERT_EQUAL(0, w.at(w.t += 1000));
  TEST_ASSERT_EQUAL(CamWifiPlan::SCAN, w.at(w.t += CAM_WIFI_NVR_AWAY_MS));
  std::string said = w.plan.describe(w.t);
  TEST_ASSERT_TRUE(said.find("on the main network: no") != std::string::npos);
  TEST_ASSERT_TRUE(said.find("it listened on the main network: no") != std::string::npos);
}

namespace {
// The keeper over the board's two saved networks, which its swap swaps; counts the reads of the joined network's name.
struct Kept {
  CamWifiKeeper k;
  CamWifiPlan::Pass p;
  std::string saved[2] = {"UZO", "Fabrica"};
  std::string on;  // the network joined, as the radio would name it
  int reads = 0;
  bool swapWorks = true;
  Kept() {
    p.now = 1000;
    p.haveMain = p.haveBackup = true;
    k.plan().triedFromStart(p.now);
  }
  int at(uint32_t now) {
    p.now = now;
    int act = k.step(
        p, [&](int i) { return saved[i]; },
        [&] {
          reads++;
          return on;
        },
        [&] {
          if (swapWorks) std::swap(saved[0], saved[1]);
          return swapWorks;
        });
    p.justLost = false;
    return act;
  }
};
}  // namespace

// Gone to the backup for the NVR and found it there: told once as a swap, never as joining the backup, nor back on
// the main network; and SWAP is the keeper's to carry out, not left for the board.
static void the_keeper_tells_a_swap_as_one_and_never_as_a_move_onto_the_backup() {
  Kept w;
  w.p.connected = true;
  w.on = "UZO";
  w.p.nvrAddress = NVR;
  w.p.nvrElsewhere = true;
  uint32_t t = 2000;
  w.at(t);
  TEST_ASSERT_EQUAL(CamWifiPlan::SCAN, w.at(t += CAM_WIFI_NVR_AWAY_MS));
  w.p.scanDone = w.p.backupSeen = true;
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_BACKUP, w.at(t += 1000));
  w.p.connected = false;
  w.p.justLost = true;
  w.p.scanDone = w.p.backupSeen = false;
  w.at(t += 100);
  w.p.connected = true;
  w.on = "Fabrica";
  w.p.nvrElsewhere = false;
  TEST_ASSERT_EQUAL(0, w.at(t += 5000));  // SWAP carried out, not returned
  TEST_ASSERT_EQUAL_STRING("Fabrica", w.saved[0].c_str());
  TEST_ASSERT_TRUE(w.k.takeSwapped());
  TEST_ASSERT_FALSE(w.k.takeSwapped());  // once
  TEST_ASSERT_EQUAL(0, w.k.takeMove());  // no move told
  TEST_ASSERT_FALSE(w.k.onBackup());
  TEST_ASSERT_EQUAL(0, w.k.plan().trying());
  w.at(t += 1000);
  TEST_ASSERT_EQUAL(0, w.k.takeMove());
}

// Each move between the networks is told once: onto the backup in an outage of the main network, and back.
static void the_keeper_tells_each_move_between_the_networks_once() {
  Kept w;
  w.at(1001 + CAM_WIFI_TRY_MS);  // the main network did not answer: trying the backup
  w.p.connected = true;
  w.on = "Fabrica";
  w.at(2000 + CAM_WIFI_TRY_MS);
  TEST_ASSERT_EQUAL(1, w.k.takeMove());
  TEST_ASSERT_TRUE(w.k.onBackup());
  TEST_ASSERT_EQUAL(2000 + CAM_WIFI_TRY_MS, w.k.onBackupSince());
  w.at(3000 + CAM_WIFI_TRY_MS);
  TEST_ASSERT_EQUAL(0, w.k.takeMove());  // once
  w.p.connected = false;
  w.p.justLost = true;
  w.at(4000 + CAM_WIFI_TRY_MS);
  w.p.connected = true;
  w.on = "UZO";
  w.at(5000 + CAM_WIFI_TRY_MS);
  TEST_ASSERT_EQUAL(-1, w.k.takeMove());  // back on the main network
  TEST_ASSERT_FALSE(w.k.onBackup());
  TEST_ASSERT_FALSE(w.k.takeSwapped());
}

// The joined network's name is a copy on the board: read once on joining, and again after a try, never on every pass.
static void the_keeper_reads_the_network_name_only_when_it_may_have_changed() {
  Kept w;
  w.p.connected = true;
  w.on = "UZO";
  for (int i = 0; i < 50; i++) w.at(2000 + i);
  TEST_ASSERT_EQUAL(1, w.reads);
  TEST_ASSERT_EQUAL_STRING("UZO", w.k.joined().c_str());
  w.p.connected = false;
  w.p.justLost = true;
  w.at(3000);
  w.p.connected = true;
  w.on = "Fabrica";
  w.at(3001);
  TEST_ASSERT_EQUAL(2, w.reads);
  TEST_ASSERT_EQUAL_STRING("Fabrica", w.k.joined().c_str());
}

// The other network does not have the NVR either: the hub goes home, and does not look again.
static void a_network_without_the_nvr_either_is_not_tried_again() {
  NvrAway w;
  TEST_ASSERT_EQUAL(CamWifiPlan::SCAN, w.at(w.t += CAM_WIFI_NVR_AWAY_MS));
  w.p.scanDone = w.p.backupSeen = true;
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_BACKUP, w.at(w.t += 1000));
  w.p.scanDone = w.p.backupSeen = false;
  TEST_ASSERT_EQUAL(0, w.at(w.t += 5000));  // joined the backup, where the NVR's address is not either: no swap
  TEST_ASSERT_EQUAL(1, w.plan.trying());
  TEST_ASSERT_EQUAL(CamWifiPlan::SCAN, w.at(w.t += CAM_WIFI_BACK_FIRST_MS));  // on the backup: looks for the main
  w.p.scanDone = w.p.mainSeen = true;
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_MAIN, w.at(w.t += 1000));
  w.p.scanDone = w.p.mainSeen = false;
  TEST_ASSERT_EQUAL(0, w.at(w.t += 5000));  // home
  for (int i = 1; i <= 4; i++) TEST_ASSERT_EQUAL(0, w.at(w.t + i * CAM_WIFI_BACK_MOST_MS));
}

// The other network was seen but would not take the hub: home again, with no setup network, and twice as long before
// the next look.
static void a_try_for_the_nvr_that_fails_goes_home_and_waits_longer() {
  NvrAway w;
  TEST_ASSERT_EQUAL(CamWifiPlan::SCAN, w.at(w.t += CAM_WIFI_NVR_AWAY_MS));
  w.p.scanDone = w.p.backupSeen = true;
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_BACKUP, w.at(w.t += 1000));
  w.p.connected = false;
  w.p.scanDone = w.p.backupSeen = false;
  TEST_ASSERT_EQUAL(CamWifiPlan::TRY_MAIN, w.at(w.t += CAM_WIFI_TRY_MS + 1));  // no OPEN_SETUP
  TEST_ASSERT_FALSE(w.plan.seekingNvr());
  w.p.connected = true;
  TEST_ASSERT_EQUAL(0, w.at(w.t += 1000));
  uint32_t looked = w.t - 1000 - CAM_WIFI_TRY_MS - 1;  // when the last scan ended
  TEST_ASSERT_EQUAL(0, w.at(looked + 2 * CAM_WIFI_NVR_AWAY_MS - 1));
  TEST_ASSERT_EQUAL(CamWifiPlan::SCAN, w.at(looked + 2 * CAM_WIFI_NVR_AWAY_MS));
}

void runBoardTests() {
  RUN_TEST(the_hub_tries_the_main_network_then_the_backup_then_opens_the_setup_network);
  RUN_TEST(the_hub_goes_back_to_its_main_network_once_it_is_seen);
  RUN_TEST(a_network_that_says_come_back_is_tried_again_first);
  RUN_TEST(a_far_ntp_reading_is_refused_once_the_clock_is_set);
  RUN_TEST(the_backup_that_joins_stays_the_backup_and_the_setup_network_closes);
  RUN_TEST(a_hub_with_no_network_saved_opens_the_setup_network_and_tries_nothing);
  RUN_TEST(someone_on_the_setup_network_stops_the_tries_until_they_leave);
  RUN_TEST(a_lost_connection_tries_the_main_network_at_once);
  RUN_TEST(an_address_is_on_a_network_by_its_mask);
  RUN_TEST(the_hub_makes_the_network_the_nvr_is_on_its_main_one);
  RUN_TEST(a_backup_joined_in_an_outage_is_not_made_the_main_network);
  RUN_TEST(an_nvr_that_listens_from_another_network_keeps_the_hub_where_it_is);
  RUN_TEST(a_network_without_the_nvr_either_is_not_tried_again);
  RUN_TEST(an_nvr_that_listened_here_and_went_off_is_not_looked_for_elsewhere);
  RUN_TEST(another_nvr_address_forgets_what_was_learnt_of_the_last);
  RUN_TEST(the_keeper_tells_a_swap_as_one_and_never_as_a_move_onto_the_backup);
  RUN_TEST(the_keeper_tells_each_move_between_the_networks_once);
  RUN_TEST(the_keeper_reads_the_network_name_only_when_it_may_have_changed);
  RUN_TEST(a_try_for_the_nvr_that_fails_goes_home_and_waits_longer);
  RUN_TEST(the_setup_network_password_is_the_compiled_one_or_the_hub_password_or_none);
  RUN_TEST(what_is_kept_through_a_restart_reads_back_only_when_this_layout_wrote_it);
  RUN_TEST(a_start_is_planned_only_after_the_hubs_own_restarts_that_someone_asked_for);
  RUN_TEST(the_time_zone_is_written_as_posix_wants_it);
  RUN_TEST(the_scheduled_restart_minute_is_its_day_and_minute_with_the_clock_set);
  RUN_TEST(a_blank_hubs_open_setup_network_waits_for_its_button);
}
