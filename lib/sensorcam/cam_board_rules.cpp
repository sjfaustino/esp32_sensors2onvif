#include "cam_board_rules.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include "cam_events.h"  // CAM_CLOCK_VALID_AFTER
#include "cam_timing.h"

// ---- Wi-Fi ----

void CamWifiPlan::triedFromStart(uint32_t now) {
  trying_ = 0;
  tryAt_ = now;
}

void CamWifiPlan::networksSwapped() {
  trying_ = 1 - trying_;
  int8_t f = fits_[0];
  fits_[0] = fits_[1];
  fits_[1] = f;
  bool h = heardOn_[0];
  heardOn_[0] = heardOn_[1];
  heardOn_[1] = h;
  onBackup_ = scanning_ = returning_ = nvrAway_ = seeking_ = false;
  backWait_ = CAM_WIFI_BACK_FIRST_MS;
  nvrWait_ = CAM_WIFI_NVR_AWAY_MS;
}

int CamWifiPlan::step(const Pass& p) {
  int act = 0;
  auto tryNetwork = [&](int i) {
    act |= i ? TRY_BACKUP : TRY_MAIN;
    trying_ = i;
    tryAt_ = p.now;
    sameTries_ = 0;
  };
  if (p.connected) {
    hadGuest_ = false;
    sameTries_ = 0;
    if (p.setupOpen) act |= CLOSE_SETUP;
    if (p.nvrAddress != nvr_) {  // none, or another: nothing learnt holds
      nvr_ = p.nvrAddress;
      fits_[0] = fits_[1] = -1;
      heardOn_[0] = heardOn_[1] = false;
    }
    if (nvr_) {
      fits_[trying_] = p.nvrElsewhere ? 0 : 1;
      heardOn_[trying_] = heardOn_[trying_] || p.nvrListening;
    }
    // On the backup it went to for the NVR, and the NVR's address is there: the backup is where the hub belongs. Only
    // then, never for an outage, which once made a backup the main network for good.
    bool found = seeking_ && trying_ == 1 && fits_[1] == 1 && fits_[0] == 0;
    seeking_ = false;
    if (found) return act | SWAP;
    if (trying_ == 0 || !p.haveMain || !p.haveBackup) {  // on the main network: back for good, so the next outage waits the least again
      onBackup_ = returning_ = false;
      backWait_ = CAM_WIFI_BACK_FIRST_MS;
      // The NVR's address is not on this network and it does not listen: the backup may be where it is, unless it is
      // known not to be.
      if (trying_ != 0 || !p.haveMain || !p.haveBackup || fits_[0] != 0 || fits_[1] == 0 || p.nvrListening || heardOn_[0]) {
        nvrAway_ = scanning_ = false;
        nvrWait_ = CAM_WIFI_NVR_AWAY_MS;
        return act;
      }
      if (!nvrAway_) {
        nvrAway_ = true;
        nvrSince_ = p.now;
        scanning_ = false;
      }
      if (scanning_) {
        if (!p.scanDone) return act;
        scanning_ = false;
        nvrSince_ = p.now;
        if (p.backupSeen) {
          tryNetwork(1);
          seeking_ = true;
        }
        return act;
      }
      if (p.now - nvrSince_ >= nvrWait_) {
        act |= SCAN;
        scanning_ = true;
      }
      return act;
    }
    nvrAway_ = false;
    if (!onBackup_) {
      onBackup_ = true;
      backSince_ = p.now;
      scanning_ = false;
    }
    if (scanning_) {
      if (!p.scanDone) return act;
      scanning_ = false;
      backSince_ = p.now;
      if (p.mainSeen) {
        tryNetwork(0);
        returning_ = true;
      }
      return act;
    }
    if (p.now - backSince_ >= backWait_) {
      act |= SCAN;
      scanning_ = true;
    }
    return act;
  }
  onBackup_ = scanning_ = false;
  if (!seeking_) nvrAway_ = false;
  if (!p.haveMain && !p.setupOpen) act |= OPEN_SETUP;
  // Lost, the main network first; not when the hub left on purpose, for the other network, whose try then goes on.
  if (p.justLost && p.haveMain && !seeking_ && !returning_) tryNetwork(0);
  bool guest = p.setupOpen && p.setupStations > 0;
  if (guest && !hadGuest_) act |= STOP_TRYING;
  hadGuest_ = guest;
  // Turned away for a moment, as by a router that still holds the connection from before a restart: the same network
  // again shortly, rather than the next one and the setup network.
  if (!guest && p.haveMain && p.turnedAway && sameTries_ < CAM_WIFI_SAME_TRIES && p.now - tryAt_ >= CAM_WIFI_SAME_AFTER_MS) {
    int tries = sameTries_ + 1;
    tryNetwork(trying_);
    sameTries_ = tries;
  }
  if (!guest && p.haveMain && p.now - tryAt_ > CAM_WIFI_TRY_MS) {
    if (returning_) {  // the main network was seen but would not take the hub: the backup again, and longer before the next look
      returning_ = false;
      backWait_ = backWait_ * 2 < CAM_WIFI_BACK_MOST_MS ? backWait_ * 2 : CAM_WIFI_BACK_MOST_MS;
    }
    if (seeking_) {  // the backup would not take the hub: the main network again, with no setup network, and longer before the next look
      seeking_ = false;
      nvrWait_ = nvrWait_ * 2 < CAM_WIFI_BACK_MOST_MS ? nvrWait_ * 2 : CAM_WIFI_BACK_MOST_MS;
      tryNetwork(0);
    } else if (trying_ == 0 && p.haveBackup) {
      tryNetwork(1);
    } else {  // neither network worked: open the setup network and keep trying behind it
      if (!p.setupOpen) act |= OPEN_SETUP;
      tryNetwork(0);
    }
  }
  return act;
}

std::string CamWifiPlan::describe(uint32_t now) const {
  auto known = [](int8_t f) { return f < 0 ? "not known" : f ? "yes" : "no"; };
  std::string s = std::string("trying the ") + (trying_ ? "backup" : "main network");
  if (!nvr_) return s + "; no NVR address";
  s += std::string("; the NVR's address on the main network: ") + known(fits_[0]) + ", on the backup: " + known(fits_[1]);
  s += std::string("; it listened on the main network: ") + (heardOn_[0] ? "yes" : "no") + ", on the backup: " + (heardOn_[1] ? "yes" : "no");
  if (seeking_) s += "; trying the backup for the NVR";
  if (nvrAway_)
    s += "; the NVR away for " + std::to_string((now - nvrSince_) / 1000) + " s, the backup looked for after " + std::to_string(nvrWait_ / 1000) +
         " s";
  return s;
}

int CamWifiKeeper::step(const CamWifiPlan::Pass& p, const std::function<std::string(int)>& savedName, const std::function<std::string()>& joinedName,
                        const std::function<bool()>& swap) {
  // Which network the hub is on can only have changed when it joined one, or the saved ones were swapped: only then is
  // a name read, each a copy on the board.
  bool fresh = p.connected && !joinedRead_;
  if (fresh) joined_ = joinedName();
  joinedRead_ = p.connected;
  int act = plan_.step(p);
  if (act & CamWifiPlan::SWAP) {
    act &= ~CamWifiPlan::SWAP;
    if (swap()) {
      plan_.networksSwapped();
      onBackup_ = false;  // on the main network now: a swap of its own, not a move between them
      swapped_ = fresh = true;
    }
  }
  std::string backup = fresh ? savedName(1) : std::string();
  if (p.connected && !backup.empty()) {
    bool b = joined_ == backup && joined_ != savedName(0);
    if (b != onBackup_) {
      onBackup_ = b;
      backupAt_ = p.now;
      move_ = b ? 1 : -1;
    }
  }
  if (act & (CamWifiPlan::TRY_MAIN | CamWifiPlan::TRY_BACKUP)) joinedRead_ = false;  // read again once joined, however quickly
  return act;
}

int CamWifiKeeper::takeMove() {
  int m = move_;
  move_ = 0;
  return m;
}

bool CamWifiKeeper::takeSwapped() {
  bool s = swapped_;
  swapped_ = false;
  return s;
}

// ---- the NVR's network ----

bool camSameNetwork(uint32_t a, uint32_t mask, uint32_t b) { return a && b && ((a ^ b) & mask) == 0; }

// ---- the clock ----

bool camNtpTaken(int64_t clockNow, int64_t reading, bool trustNext, int64_t notBefore) {
  if (trustNext) return true;
  if (clockNow < (int64_t)CAM_CLOCK_VALID_AFTER) return notBefore <= 0 || reading >= notBefore - (int64_t)CAM_NTP_MOST_STEP_S;
  int64_t step = reading - clockNow;
  return (step < 0 ? -step : step) <= CAM_NTP_MOST_STEP_S;
}

// ---- the setup network's password ----

CamSetupKey camSetupKey(const std::string& compiled, const std::string& hubPassword, std::string& out) {
  out = compiled.size() >= 8 ? compiled : hubPassword;
  if (out.empty()) return CAM_SETUP_OPEN;
  return out.size() >= 8 ? CAM_SETUP_LOCKED : CAM_SETUP_OFF;
}

bool camSetupMayOpen(CamSetupKey key, const CamSetupButton& b, uint32_t now, int stations) {
  if (key == CAM_SETUP_OFF) return false;
  if (key != CAM_SETUP_OPEN || !b.fitted) return true;
  return stations > 0 || (b.pressed && now - b.pressedAt < CAM_OPEN_SETUP_MS);
}

// ---- what is kept through a restart ----

static_assert(sizeof(CamKept) == 20 && offsetof(CamKept, cause) == 4 && offsetof(CamKept, updateMark) == 8 && offsetof(CamKept, needNvr) == 12 &&
                  offsetof(CamKept, notificationsWaiting) == 16,
              "what is kept through a restart changed: change CAM_KEPT_MARK, then these checks");
static_assert(RESTART_CAUSES == 15, "a new restart cause: add it at the end, so a cause kept by the firmware before still means the same");

static const char* const RESTART_TEXT[RESTART_CAUSES] = {"Software restart",
                                                         "WiFi lost for 5 minutes",
                                                         "Low memory",
                                                         "Server stalled",
                                                         "Router stopped answering",
                                                         "New WiFi settings",
                                                         "New web, port or address settings",
                                                         "Fixed address could not reach the router",
                                                         "Scheduled restart",
                                                         "Settings reset",
                                                         "Restart button",
                                                         "Firmware update",
                                                         "Settings restored",
                                                         "New keys",
                                                         "Memory cut into small pieces"};

const char* camRestartText(uint32_t cause) { return RESTART_TEXT[cause < RESTART_CAUSES ? cause : RESTART_UNKNOWN]; }

bool camStartPlanned(bool softwareReset, uint32_t cause) {
  if (!softwareReset) return false;
  switch (cause) {
    case RESTART_NEW_WIFI:
    case RESTART_NEW_SETTINGS:
    case RESTART_SCHEDULED:
    case RESTART_SETTINGS_RESET:
    case RESTART_BUTTON:
    case RESTART_FIRMWARE:
    case RESTART_RESTORED:
    case RESTART_NEW_KEYS: return true;
    default: return false;
  }
}

uint32_t camReadKept(CamKept& kept, bool softwareReset, uint32_t* lost) {
  // The layout before this one is this one's start, so a firmware update across them keeps why and its proof.
  bool v1 = kept.mark == CAM_KEPT_MARK_V1, ours = kept.mark == CAM_KEPT_MARK || v1;
  uint32_t cause = softwareReset && ours && kept.cause < RESTART_CAUSES ? kept.cause : (uint32_t)RESTART_UNKNOWN;
  if (lost) *lost = ours && !v1 && kept.notificationsWaiting <= 1000 ? kept.notificationsWaiting : 0;
  kept.notificationsWaiting = 0;
  if (!ours) kept.updateMark = 0;  // not this layout's, so not an update to prove either
  kept.mark = CAM_KEPT_MARK;
  kept.cause = RESTART_UNKNOWN;
  return cause;
}

void camKeepCause(CamKept& kept, uint32_t cause) {
  kept.mark = CAM_KEPT_MARK;
  kept.cause = cause;
}

void camKeepUpdate(CamKept& kept, bool nvrListening) {
  kept.updateMark = CAM_UPDATE_MARK;
  kept.needNvr = nvrListening;
}

uint32_t camStartCause(uint32_t kept, bool softwareReset, bool firmwareChanged) {
  return kept == RESTART_UNKNOWN && softwareReset && firmwareChanged ? (uint32_t)RESTART_FIRMWARE : kept;
}

bool camUpdateNeedsNvr(const CamKept& kept) { return kept.updateMark == CAM_UPDATE_MARK && kept.needNvr; }

void camForgetUpdate(CamKept& kept) { kept.updateMark = 0; }

// ---- the clock ----

static std::string tzName(int minutes) {
  char b[12];
  snprintf(b, sizeof(b), "<%c%02d%02d>", minutes < 0 ? '-' : '+', abs(minutes) / 60, abs(minutes) % 60);
  return b;
}

// Its sign is the opposite of the usual one: UTC+1 is written as -1.
std::string camPosixTz(int offsetMinutes, int dst) {
  char offset[10];
  snprintf(offset, sizeof(offset), "%c%d:%02d", offsetMinutes < 0 ? '+' : '-', abs(offsetMinutes) / 60, abs(offsetMinutes) % 60);
  std::string tz = tzName(offsetMinutes) + offset;
  char rule[32];
  if (dst == 1) {  // Europe changes at 01:00 UTC everywhere
    int hour = offsetMinutes / 60;
    snprintf(rule, sizeof(rule), ",M3.5.0/%d,M10.5.0/%d", 1 + hour, 2 + hour);
    tz += tzName(offsetMinutes + 60) + rule;
  } else if (dst == 2) {
    tz += tzName(offsetMinutes + 60) + ",M3.2.0/2,M11.1.0/2";
  }
  return tz;
}

bool camScheduledMinute(const CamSchedule& s, int weekday, int minuteOfDay) {
  if (!s.on || weekday < 0 || minuteOfDay < 0) return false;
  return (s.day < 0 || s.day == weekday) && minuteOfDay == s.minute;
}
