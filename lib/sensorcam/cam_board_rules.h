// The board's own decisions, kept here, away from the radio and the chip, so the unit tests can drive them: which Wi-Fi
// network to try and when the setup network opens, what that network's password is, what is kept through a restart and
// why the hub last started, and the clock's time zone and restart minute. src/ carries out what they decide. Every time
// is in cam_timing.h.
#pragma once
#include <stdint.h>
#include <functional>
#include <string>
#include "cam_config.h"
#include "cam_timing.h"

// ---- Wi-Fi ----

// Off the network, the hub tries the main network, then the backup, each for CAM_WIFI_TRY_MS, with the setup network
// open behind them once neither worked or none is saved; it closes once the hub is back on. Someone on the setup network
// stops the tries, as they move the radio and would drop that person.
//
// The NVR decides, over the order the networks were saved in: the hub learns, on each network it joins, whether the
// NVR's address is on it. On the main network without it, while the NVR does not listen, it looks for the backup now
// and then and tries it, as an NVR that cannot reach the hub records nothing; should the NVR's address be on the backup,
// the backup becomes the main network, saved (SWAP), so every start and outage after goes to it first. An NVR that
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
    // The NVR: its address, 0 for none; on the network joined, whether it is not on it, and whether the NVR listens.
    // What was learnt of it is forgotten when its address changes, as that is another NVR, or the same one elsewhere.
    uint32_t nvrAddress = 0;
    bool nvrElsewhere = false, nvrListening = false;
  };
  int step(const Pass& p);                             // the actions, as bits
  void triedFromStart(uint32_t now);                   // the board's first try, at the start
  bool guest() const { return hadGuest_; }             // someone is on the setup network, whom a restart would throw off
  int trying() const { return trying_; }               // 0 the main network, 1 the backup
  bool seekingNvr() const { return nvrLook_.trying; }  // trying the backup, as the NVR is not on the main network
  void networksSwapped();                              // the board swapped them, as SWAP asked: the joined one is the main
  // What it knows, in a line, for the serial command wifi-state: the network tried, where the NVR's address is and
  // where it listened, and whether the hub is looking for it.
  std::string describe(uint32_t now) const;

 private:
  int trying_ = 0;
  uint32_t nvr_ = 0;  // the NVR address what follows was learnt for
  // Whether the NVR's address is on each network, as last joined: -1 not known, 0 no, 1 yes.
  int8_t fits_[2] = {-1, -1};
  // The NVR listened while the hub was on each network: there it reaches the hub, across a router if not on it, so an
  // NVR off for a while there is not looked for elsewhere.
  bool heardOn_[2] = {false, false};
  // Looking for the other network now and then from the one joined, without leaving it, and trying it once seen: when
  // its wait is up a scan, and once that is done, a try if it saw it. A try that fails doubles the wait, up to
  // CAM_WIFI_BACK_MOST_MS, so a network that is seen but will not take the hub is not tried over and over.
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
  // On the backup, for the main network: where the hub belongs, with the NVR, so a moment's outage of it must not keep
  // the hub away for good.
  Lookout back_{CAM_WIFI_BACK_FIRST_MS};
  // On the main network without the NVR, which does not listen, for the backup, where the NVR may be.
  Lookout nvrLook_{CAM_WIFI_NVR_AWAY_MS};
  int sameTries_ = 0;  // the network being tried, tried again after turning the hub away
  uint32_t tryAt_ = 0;
  bool hadGuest_ = false;
};

// The plan as the board carries it out, every decision but the radio's and the flash's own: the plan's step, the
// swap it asks for, and which network the hub is on, noted after both, so a swap is never told as a move onto the
// backup; and when the joined network's name is read, which is a copy on the board, so only once it may have changed.
class CamWifiKeeper {
 public:
  // One pass. savedName(0 or 1) is a saved network's name, as the swap leaves it; joinedName() reads the joined one's;
  // swap() swaps the saved networks, saved, and says whether it did. The actions left for the board: the plan's, without SWAP.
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

// Whether an NTP reading is taken: always when told to trust the next one, as after the Time page saves NTP. While the
// clock is not set, as after a start, any reading no earlier than notBefore, the last time the hub knew it was running
// (0 when not known), give or take CAM_NTP_MOST_STEP_S: time does not go back, and after a power cut someone may answer
// the hub's NTP. Otherwise only one within CAM_NTP_MOST_STEP_S of the clock.
bool camNtpTaken(int64_t clockNow, int64_t reading, bool trustNext, int64_t notBefore = 0);

// ---- the NVR's network ----

// Whether address b is on the network of address a with the mask, all three in the same byte order, as inet_addr and
// the board's Wi-Fi give them. False when either address is none (0).
bool camSameNetwork(uint32_t a, uint32_t mask, uint32_t b);

// ---- the setup network's password ----

enum CamSetupKey {
  CAM_SETUP_OPEN,    // a blank hub, with no password yet: its setup page asks for one first
  CAM_SETUP_LOCKED,  // with the password in out, under WPA3
  CAM_SETUP_OFF,     // a hub password too short for Wi-Fi, from an old firmware: no setup network rather than an open one
};
// The one from secrets.h when it has 8 characters or more, else the hub password.
CamSetupKey camSetupKey(const std::string& compiled, const std::string& hubPassword, std::string& out);

// A blank hub's setup network has no password, so anyone in range could set the hub up as their own before its owner
// does. It opens only after someone presses the hub's button, and stays open CAM_OPEN_SETUP_MS after the last press,
// and while someone is on it. A setup network with a password opens as ever. A board with no button opens it as ever.
const uint32_t CAM_OPEN_SETUP_MS = 15 * 60 * 1000;
struct CamSetupButton {
  bool fitted = true;    // the board has a button for it
  bool pressed = false;  // since the start
  uint32_t pressedAt = 0;
};
bool camSetupMayOpen(CamSetupKey key, const CamSetupButton& b, uint32_t now, int stations);

// ---- what is kept through a restart ----

// Why the hub restarted itself. New causes go at the end, so a cause kept by the firmware before means the same.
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

// Kept in the memory a restart leaves alone: why the hub restarted itself, and, set as an update starts, whether the NVR
// was listening then, so the new firmware must get it listening again before it is kept. Written by one firmware and
// read by the next, so its layout is fixed: changing it fails the build until CAM_KEPT_MARK changes too.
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
// At the start: reads why the hub last started, and leaves kept ready for this firmware. What this firmware's layout
// did not write, after a power cut or from a firmware that kept these elsewhere, reads as an unknown cause and no
// update to prove.
// lost: the notifications waiting when the hub stopped, from any restart the memory survives, not a power cut.
uint32_t camReadKept(CamKept& kept, bool softwareReset, uint32_t* lost = nullptr);
void camKeepCause(CamKept& kept, uint32_t cause);
void camKeepUpdate(CamKept& kept, bool nvrListening);
bool camUpdateNeedsNvr(const CamKept& kept);
// Why the hub started, once it knows whether its firmware changed: a software restart that left no cause, onto another
// firmware, is an update, as when the firmware before kept its cause where this one does not look.
uint32_t camStartCause(uint32_t kept, bool softwareReset, bool firmwareChanged);
void camForgetUpdate(CamKept& kept);

// ---- the clock ----

// The POSIX time zone for an offset from UTC in minutes and a summer time rule: 0 none, 1 Europe's, 2 North America's.
std::string camPosixTz(int offsetMinutes, int dst);
// Whether this local minute is the one the restart schedule names. weekday 0 is Sunday; -1 for a clock not set.
bool camScheduledMinute(const CamSchedule& s, int weekday, int minuteOfDay);
