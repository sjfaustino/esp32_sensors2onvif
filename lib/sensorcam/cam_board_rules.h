// The board's decisions, apart from the radio and chip so unit tests can drive them: Wi-Fi, the setup network, what is
// kept through a restart, and the clock. src/ carries them out; the times are in cam_timing.h.
#pragma once
#include <stdint.h>
#include <functional>
#include <string>
#include "cam_config.h"
#include "cam_timing.h"

// ---- Wi-Fi ----

// Off the network, the hub tries the main network, then the backup, each for CAM_WIFI_TRY_MS, opening the setup network
// once neither worked; it closes once back on. Someone on the setup network stops the tries, which would drop them.
//
// The NVR outranks the saved order: on the main network without the NVR's address, while the NVR does not listen, the
// hub looks for the backup now and then; if the NVR's address is there, the networks are swapped (SWAP). An NVR that
// listens across a router keeps the hub where it is.
class CamWifiPlan {
 public:
  enum Action : int {  // to carry out in this order
    CLOSE_SETUP = 2,
    OPEN_SETUP = 4,
    TRY_MAIN = 8,
    TRY_BACKUP = 16,
    STOP_TRYING = 32,  // someone came onto the setup network: leave the network being tried
    SCAN = 64,         // look for the other network, in the background, without leaving the one joined
    SWAP = 128,        // the NVR is on the backup and not the main network: swap them, saved, then networksSwapped()
  };
  struct Pass {
    uint32_t now = 0;
    bool connected = false;
    bool justLost = false;    // the connection went since the last pass
    bool turnedAway = false;  // the network being tried said to come back in a moment, since that try
    bool haveMain = false, haveBackup = false;
    bool setupOpen = false;   // as the board has it: opening it can fail
    int setupStations = 0;    // devices on it
    bool scanDone = false;    // the scan SCAN asked for has ended
    bool mainSeen = false;    // and found the main network
    bool backupSeen = false;  // or the backup
    // The NVR's address (0 for none), whether it is off the joined network, and whether it listens. What was learnt is
    // forgotten when the address changes.
    uint32_t nvrAddress = 0;
    bool nvrElsewhere = false, nvrListening = false;
  };
  int step(const Pass& p);                             // the actions, as bits
  void triedFromStart(uint32_t now);                   // the board's first try, at the start
  bool guest() const { return hadGuest_; }             // someone is on the setup network, whom a restart would throw off
  int trying() const { return trying_; }               // 0 the main network, 1 the backup
  bool seekingNvr() const { return nvrLook_.trying; }  // trying the backup, as the NVR is not on the main network
  void networksSwapped();                              // the board swapped them, as SWAP asked: the joined one is the main
  // One line for the serial command wifi-state.
  std::string describe(uint32_t now) const;

 private:
  int trying_ = 0;
  uint32_t nvr_ = 0;  // the NVR address what follows was learnt for
  // Whether the NVR's address is on each network, as last joined: -1 not known, 0 no, 1 yes.
  int8_t fits_[2] = {-1, -1};
  // The NVR listened while the hub was on each network, so a later outage there is not a reason to look elsewhere.
  bool heardOn_[2] = {false, false};
  // Scans for the other network now and then without leaving the joined one, and tries it once seen. A failed try
  // doubles the wait, up to CAM_WIFI_BACK_MOST_MS.
  struct Lookout {
    enum { NOTHING, SCAN, TRY };
    uint32_t first, wait, since = 0;
    bool on = false, scanning = false, trying = false;
    explicit Lookout(uint32_t firstWait) : first(firstWait), wait(firstWait) {}
    int look(uint32_t now, bool scanDone, bool seen);  // one pass while it looks; its wait starts at the first
    void off() { on = scanning = false; }
    void home() {  // where it looked from is good again: it starts afresh next time
      off();
      trying = false;
      wait = first;
    }
    void failed() {
      trying = false;
      wait = wait * 2 < CAM_WIFI_BACK_MOST_MS ? wait * 2 : CAM_WIFI_BACK_MOST_MS;
    }
  };
  // On the backup, for the main network, so a moment's outage there does not keep the hub away for good.
  Lookout back_{CAM_WIFI_BACK_FIRST_MS};
  // On the main network without the NVR, which does not listen, for the backup, where the NVR may be.
  Lookout nvrLook_{CAM_WIFI_NVR_AWAY_MS};
  int sameTries_ = 0;  // the network being tried, tried again after turning the hub away
  uint32_t tryAt_ = 0;
  bool hadGuest_ = false;
};

// The plan as the board carries it out: the step, the swap, and which network the hub is on, noted after both so a swap
// is never told as a move onto the backup. The joined name is read only when it may have changed.
class CamWifiKeeper {
 public:
  // One pass; returns the plan's actions without SWAP, which swap() carries out. savedName(0 or 1) as the swap leaves them.
  int step(const CamWifiPlan::Pass& p, const std::function<std::string(int)>& savedName, const std::function<std::string()>& joinedName,
           const std::function<bool()>& swap);
  CamWifiPlan& plan() { return plan_; }
  const std::string& joined() const { return joined_; }  // the network joined, as last read
  bool onBackup() const { return onBackup_; }            // by the network joined; kept as it was while off both
  uint32_t onBackupSince() const { return backupAt_; }
  int takeMove();      // +1 when the hub joined its backup since the last call, -1 back on its main one, else 0
  bool takeSwapped();  // true once after the backup became the main network, as the NVR is on it

 private:
  CamWifiPlan plan_;
  std::string joined_;
  bool joinedRead_ = false;
  bool onBackup_ = false;
  uint32_t backupAt_ = 0;
  int move_ = 0;
  bool swapped_ = false;
};

// ---- the clock ----

// Whether an NTP reading is taken: always with trustNext; while the clock is not set, any no earlier than notBefore (the
// hub's last known running time, 0 unknown) less CAM_NTP_MOST_STEP_S; otherwise within CAM_NTP_MOST_STEP_S of the clock.
bool camNtpTaken(int64_t clockNow, int64_t reading, bool trustNext, int64_t notBefore = 0);

// ---- the NVR's network ----

// Whether b is on a's network with the mask, all in one byte order. False when either is 0.
bool camSameNetwork(uint32_t a, uint32_t mask, uint32_t b);

// ---- the setup network's password ----

enum CamSetupKey {
  CAM_SETUP_OPEN,    // a blank hub, with no password yet: its setup page asks for one first
  CAM_SETUP_LOCKED,  // with the password in out, under WPA3
  CAM_SETUP_OFF,     // a hub password too short for Wi-Fi, from an old firmware: no setup network rather than an open one
};
// The one from secrets.h when it has 8 characters or more, else the hub password.
CamSetupKey camSetupKey(const std::string& compiled, const std::string& hubPassword, std::string& out);

// A blank hub's open setup network appears only after its button is pressed, so no one in range claims it first. It
// stays open CAM_OPEN_SETUP_MS after the last press and while someone is on it. Without a button, or with a password,
// it opens as usual.
const uint32_t CAM_OPEN_SETUP_MS = 15 * 60 * 1000;
struct CamSetupButton {
  bool fitted = true;    // the board has a button for it
  bool pressed = false;  // since the start
  uint32_t pressedAt = 0;
};
bool camSetupMayOpen(CamSetupKey key, const CamSetupButton& b, uint32_t now, int stations);

// ---- what is kept through a restart ----

// Why the hub restarted itself. New causes go at the end, as firmwares read each other's.
enum RestartCause : uint32_t {
  RESTART_UNKNOWN,
  RESTART_WIFI_LOST,
  RESTART_LOW_MEMORY,
  RESTART_STALLED,
  RESTART_ROUTER_SILENT,
  RESTART_NEW_WIFI,
  RESTART_NEW_SETTINGS,
  RESTART_BAD_FIXED_ADDRESS,
  RESTART_SCHEDULED,
  RESTART_SETTINGS_RESET,
  RESTART_BUTTON,
  RESTART_FIRMWARE,
  RESTART_RESTORED,
  RESTART_NEW_KEYS,
  RESTART_CUT_UP_MEMORY,
  RESTART_CAUSES
};
const char* camRestartText(uint32_t cause);  // as Device Info shows it
// Asked for by someone, not a crash, a watchdog, a power cut or one of the hub's own restarts for a fault.
bool camStartPlanned(bool softwareReset, uint32_t cause);

// In memory a restart leaves alone: why the hub restarted, and, set as an update starts, whether the NVR was listening,
// which the new firmware must restore before it is kept. Read across firmwares, so changing the layout fails the build
// until CAM_KEPT_MARK changes too.
struct CamKept {
  uint32_t mark;
  uint32_t cause;  // a RestartCause
  uint32_t updateMark;
  uint32_t needNvr;
  uint32_t notificationsWaiting;  // as last noted: lost with the restart, so the "hub started" event says how many
};
const uint32_t CAM_KEPT_MARK = 0x4B505432;     // "KPT2": the layout above
const uint32_t CAM_KEPT_MARK_V1 = 0x4B505431;  // "KPT1": the same without notificationsWaiting, read as its start
const uint32_t CAM_UPDATE_MARK = 0x50524F46;   // "PROF"
// At the start: why the hub last started, leaving kept ready for this firmware. Anything not in this layout (a power cut)
// reads as an unknown cause. lost: the notifications waiting when it stopped.
uint32_t camReadKept(CamKept& kept, bool softwareReset, uint32_t* lost = nullptr);
void camKeepCause(CamKept& kept, uint32_t cause);
void camKeepUpdate(CamKept& kept, bool nvrListening);
bool camUpdateNeedsNvr(const CamKept& kept);
// Why the hub started: a software restart onto another firmware that left no cause is an update.
uint32_t camStartCause(uint32_t kept, bool softwareReset, bool firmwareChanged);
void camForgetUpdate(CamKept& kept);

// ---- the clock ----

// The POSIX time zone for an offset from UTC in minutes and a summer time rule: 0 none, 1 Europe's, 2 North America's.
std::string camPosixTz(int offsetMinutes, int dst);
// Whether this local minute is the one the restart schedule names. weekday 0 is Sunday; -1 for a clock not set.
bool camScheduledMinute(const CamSchedule& s, int weekday, int minuteOfDay);
