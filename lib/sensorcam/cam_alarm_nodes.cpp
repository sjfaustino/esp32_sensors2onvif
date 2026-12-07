// CamAlarm: each node's upkeep: signal and battery over time, its info, what goes with each confirmation, its firmware
// update, and asking it to blink, be placed or send a test alert.
#include "cam_alarm.h"
#include "cam_confirm_rules.h"
#include "cam_node_files.h"
#include "cam_number.h"
#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <new>
#include "cam_auth.h"
#include "cam_frames.h"
#include "cam_net.h"
#include "cam_soap.h"
#include "cam_text.h"
#include "cam_server_internal.h"

// Averages the signal over each hour into signal.txt. Needs the clock; out of memory loses only that hour.
void CamAlarm::noteSignalHour(int id, int8_t rssi) {
  time_t t = chip_->wallTime();
  if (t < CAM_CLOCK_VALID_AFTER) return;
  Node& node = table_.nodeOf(id);
  int64_t hour = (int64_t)t / CAM_SIGNAL_HOUR_S * CAM_SIGNAL_HOUR_S;
  if (hour != node.signalHour && node.signalCount) {
    try {
      std::string path = camMacText(node.mac) + "/signal.txt", text;
      std::vector<CamSignalPoint> points;
      if (!storage_.readFile(path, text, 8192) || !camParseSignalLog(text, points)) points.clear();
      CamSignalPoint p;
      p.t = node.signalHour;
      p.average = (int8_t)(node.signalSum / node.signalCount);
      p.weakest = node.signalWeakest;
      camAddSignalPoint(points, p);
      text = camSignalLogText(points);
      storage_.writeFile(path, text.data(), text.size());
      // Far below its usual for hours in a row (something in the way, or the node moved): told once, until it recovers.
      int usual = camSignalUsual(points);
      node.signalUsual = (int8_t)usual;
      node.signalLowHours = usual && p.average <= usual - CAM_SIGNAL_DROP_DB ? (uint8_t)(node.signalLowHours + 1) : 0;
      if (node.signalLowHours >= CAM_SIGNAL_DROP_HOURS && !node.signalDropped) {
        node.signalDropped = true;
        nodeEvent(id, CAM_EVENT_SIGNAL_DROPPED, true);
      } else if (node.signalDropped && usual && p.average >= usual - CAM_SIGNAL_BACK_DB) {
        node.signalDropped = false;
      }
    } catch (const std::bad_alloc&) {
      failures_.note();
    }
    node.signalCount = 0;
  }
  if (hour != node.signalHour) {
    node.signalHour = hour;
    node.signalSum = 0;
    node.signalCount = 0;
    node.signalWeakest = 0;
  }
  if (node.signalCount < 0xFFFF) {
    node.signalSum += rssi;
    node.signalCount++;
    if (!node.signalWeakest || rssi < node.signalWeakest) node.signalWeakest = rssi;
  }
}

bool CamAlarm::setWalkTest(const uint8_t mac[6], uint32_t until) {
  Node* node = table_.nodeByMac(mac);
  if (node) node->walkUntil = until;
  return node != nullptr;
}

bool CamAlarm::setPlacing(const uint8_t mac[6], bool on) {
  Node* node = table_.nodeByMac(mac);
  if (node) node->placeUntil = on ? (millis_() + CAM_PLACE_MS) | 1 : 0;  // never 0, which means not
  return node != nullptr;
}

bool CamAlarm::setFinding(const uint8_t mac[6], bool on) {
  Node* node = table_.nodeByMac(mac);
  if (!node) return false;
  node->findAsked = on;
  node->findSent = false;
  return true;
}

bool CamAlarm::setNodeTest(const uint8_t mac[6], bool on) {
  Node* node = table_.nodeByMac(mac);
  if (!node) return false;
  node->testAsked = on;
  node->testSent = false;
  return true;
}

int CamAlarm::placingLeftS(const Node& node) const {
  int32_t left = (int32_t)(node.placeUntil - millis_());
  return node.placeUntil && left > 0 ? (left + 999) / 1000 : 0;
}

int CamAlarm::faultsToday(const Node& node) const {
  int n = 0;
  for (int i = 0; i < node.faults && i < Node::FAULTS_KEPT; i++) n += millis_() - node.faultsAt[i] < CAM_FAULTS_WITHIN_MS;
  return n;
}

void CamAlarm::updateAsked(int id, uint32_t size) {
  Node& node = table_.nodeOf(id);
  node.updating = true;
  node.updateAt = millis_();
  node.updateSize = size;
}

// A node fetches from the start each time, so an offset of 0, or one before the last, is a fetch beginning again.
void CamAlarm::updateReached(int id, uint32_t offset, uint32_t end) {
  Node& node = table_.nodeOf(id);
  node.updateEnd = end;
  uint32_t now = millis_();
  if (offset == 0 || offset < node.updateOffset) {
    node.updateFrom = offset;
    node.updateBegan = now;
    node.updateMovedAt = now;
  } else if (offset > node.updateOffset) {
    node.updateMovedAt = now;
  }
  node.updateOffset = offset;
}

// Counted, and shown on the Nodes and pairing page: a node that keeps failing has a wrong key, or someone is trying keys.
void CamAlarm::refuseSignature(int id) {
  table_.healthOf(id).refused++;
  table_.healthOf(id).refusal = "wrong signature";
}

// From the chip's random source, else a count mixed with the time: not secret, but never repeated, which is what matters.
uint32_t CamAlarm::freshNumber() {
  uint32_t x;
  if (chip_->random32(x) && x) return x;
  x = ++freshCount_ * 2654435761u ^ millis_() ^ 0x9E3779B9u;
  x ^= x >> 16;
  x *= 0x85EBCA6Bu;
  x ^= x >> 13;
  return x ? x : 1;  // 0 means none
}

// What goes to a node with each confirmation. No heap: it is part of confirming an alert.
S2oForNode CamAlarm::forNode(int id) const {
  const Slot& s = table_.slotOf(id);
  const Node& node = table_.nodeOf(id);
  S2oForNode e;
  time_t t = chip_->wallTime();
  if (t >= CAM_CLOCK_VALID_AFTER) e.hubTime = (uint32_t)t;
  e.everyS = node.settings.everyS;
  // Repeats must come within the shortest hold of the node's sensors, or the alert lapses between them.
  uint32_t repeat = node.settings.repeatS;
  for (int i = 0; repeat && i < CAM_MAX_SENSORS; i++) {
    if (!table_.slotOf(i + 1).used || memcmp(table_.slotOf(i + 1).mac, s.mac, 6) != 0) continue;
    uint32_t hold = holdFor(i + 1) / 1000;
    if (repeat >= hold) repeat = hold > 1 ? hold - 1 : 1;
  }
  e.repeatS = (uint16_t)repeat;
  e.walkUntil = e.hubTime && node.walkUntil > e.hubTime ? node.walkUntil : 0;
  e.update = updateReady(id);
  // Hardware set on the page that the node does not run yet, if it says what it runs.
  e.hardware = node.settings.hwSet && node.info.hasHardware && !(node.info.hardware == node.settings.hw);
  e.place = placingLeftS(node) > 0;
  e.find = node.findAsked;
  e.readsExtras = true;
  e.longRange = node.settings.longRange == CAM_LONG_RANGE_ALWAYS;
  e.longRangeAllowed = node.settings.longRange == CAM_LONG_RANGE_AUTO;
  e.more = node.info.takesMore;
  e.testAlert = e.more && node.testAsked;
  e.fresh = node.fresh;
  return e;
}

// Offered while the node runs another version, unless it undid this one or is saving its battery.
bool CamAlarm::updateReady(int id) const {
  const CamNodeInfo& info = table_.nodeOf(id).info;
  const CamNodeImage* f = images_.forChip(info.chip);
  if (!f || info.version.empty() || info.version == f->version || info.refused == f->number || info.saving) return false;
  // Tried on one node first: the others wait until it has run it for a day, by the hub's clock, and is still well.
  time_t t = chip_->wallTime();
  if (f->pilot == camMacText(table_.slotOf(id).mac)) return true;
  return f->passed(t >= CAM_CLOCK_VALID_AFTER ? (uint32_t)t : 0) && !pilotTrouble(*f);
}

// A pilot the firmware broke goes silent, so the day alone proves nothing: it must still exist, run it, and be heard.
const char* CamAlarm::pilotTrouble(const CamNodeImage& f) const {
  uint8_t mac[6];
  if (f.pilot.empty()) return nullptr;
  int id = camParseMac(f.pilot, mac) ? table_.findNode(mac) : 0;
  if (!id) return "gone";
  const CamNodeInfo& info = table_.nodeOf(id).info;
  if (info.refused == f.number) return "undone";
  if (!f.pilotRan) return nullptr;  // its day has not begun, so there is nothing to hold yet
  if (info.version != f.version) return "not-running";
  bool heard = false, silent = true;  // silent: every sensor of it is
  for (int i = 1; i <= CAM_MAX_SENSORS; i++) {
    const Slot& s = table_.slotOf(i);
    if (!s.used || memcmp(s.mac, mac, 6) != 0) continue;
    heard = heard || table_.healthOf(i).heard;
    silent = silent && table_.healthOf(i).silent;
  }
  return silent ? "silent" : !heard ? "not-heard" : nullptr;
}

// A reading every few hours goes to battery.txt. Needs the clock; out of memory skips only this reading.
void CamAlarm::noteBattery(int id, uint8_t percent) {
  time_t t = chip_->wallTime();
  Node& node = table_.nodeOf(id);
  if (t < CAM_CLOCK_VALID_AFTER || (node.batteryAt && t >= node.batteryAt && t - node.batteryAt < CAM_BATTERY_POINT_EVERY_S)) return;
  try {
    std::string path = camMacText(node.mac) + "/battery.txt", text;
    std::vector<CamBatteryPoint> points;
    if (!storage_.readFile(path, text, 8192) || !camParseBatteryLog(text, points)) points.clear();
    bool added = camAddBatteryPoint(points, t, percent);
    if (added) {
      text = camBatteryLogText(points);
      storage_.writeFile(path, text.data(), text.size());
    }
    int days = camBatteryDaysLeft(points);
    node.batteryAt = points.empty() ? t : points.back().t;
    node.daysLeft = days;
    int first = table_.findNode(node.mac);  // logged once for the node, on its first sensor
    if (days >= 0 && days < 7 && !node.runningOut) {
      node.runningOut = true;
      S2oReport r;
      r.battery = percent;
      logEvent(first, r, false, CAM_EVENT_BATTERY_RUNNING_OUT);
      outside_.notifyHook(first, CAM_EVENT_BATTERY_RUNNING_OUT, false);
    } else if (days < 0 || days > 14) {
      node.runningOut = false;
    }
  } catch (const std::bad_alloc&) {
    failures_.note();
  }
}

const std::vector<CamWeatherDay>& CamAlarm::weatherDays() const {
  static const std::vector<CamWeatherDay> none;
  return weather_ ? weather_->days() : none;
}

int32_t CamAlarm::localDay(time_t t) const {
  int minute = chip_->localMinute();
  if (t < CAM_CLOCK_VALID_AFTER || minute < 0) return 0;
  int offset = (minute - (int)((t / 60) % 1440) + 1440 + 720) % 1440 - 720;  // minutes ahead of UTC
  return (int32_t)((t + offset * 60) / 86400);
}

CamSolarForecast CamAlarm::solarForecast(int id) const {
  const Node& node = table_.nodeOf(id);
  const S2oHardware& hw = node.info.hardware;
  uint8_t percent = table_.healthOf(id).battery;
  return camSolarForecast(node.solarDays, weatherDays(), localDay(chip_->wallTime()), percent <= 100 ? percent : -1,
                          hw.chargePin != S2O_PIN_NONE || hw.fullPin != S2O_PIN_NONE);
}

// Each info of a node that says its charging is a reading: its day's figures go to solar.txt when the day changes, and
// every few hours, so a restart loses little. Then its forecast: running low, or not charging on sunny days, is logged
// and sent once, until it is over.
void CamAlarm::noteSolar(int id) {
  Node& node = table_.nodeOf(id);
  uint8_t percent = table_.healthOf(id).battery;
  time_t t = chip_->wallTime();
  int32_t day = localDay(t);
  if (percent > 100 || !day) return;
  try {
    std::string path = camMacText(node.mac) + "/solar.txt";
    if (!node.solarLoaded) {
      std::string text;
      if (!storage_.readFile(path, text, 4096) || !camParseSolarLog(text, node.solarDays)) node.solarDays.clear();
      node.solarLoaded = true;
    }
    CamSolarReading r;
    r.t = t;
    r.day = day;
    r.minute = chip_->localMinute();
    r.percent = percent;
    r.charge = node.info.charge;
    int32_t lastDay = node.solarDays.empty() ? 0 : node.solarDays.back().day;
    bool changed = camSolarAdd(node.solarDays, node.solarLast.percent >= 0 ? &node.solarLast : nullptr, r, weatherDays());
    node.solarLast = r;
    if (changed && (day != lastDay || t - node.solarSavedAt >= 3 * 3600)) {
      std::string text = camSolarLogText(node.solarDays);
      storage_.writeFile(path, text.data(), text.size());
      node.solarSavedAt = t;
    }
    CamSolarForecast f = solarForecast(id);
    S2oReport report;
    report.battery = percent;
    if (f.lowDay && !node.solarLow) {
      node.solarLow = true;
      logEvent(id, report, false, CAM_EVENT_SOLAR_LOW);
      outside_.notifyHook(id, CAM_EVENT_SOLAR_LOW, false);
    } else if (f.ready && !f.lowDay && !f.days.empty()) {
      bool clear = true;
      for (const CamSolarForecast::Day& d : f.days) clear = clear && d.percent > 2 * CAM_SOLAR_LOW_PERCENT;
      if (clear) node.solarLow = false;
    }
    if (f.notCharging && !node.notCharging) {
      node.notCharging = true;
      logEvent(id, report, false, CAM_EVENT_NOT_CHARGING);
      outside_.notifyHook(id, CAM_EVENT_NOT_CHARGING, false);
    } else if (r.charge == CAM_CHARGE_ON || r.charge == CAM_CHARGE_FULL) {
      node.notCharging = false;
    }
  } catch (const std::bad_alloc&) {
    failures_.note();
  }
}

// Saved only when it changes. A node's restart for a fault, such as a brownout, is logged: it shows a node failing early.
void CamAlarm::nodeInfoPacket(const uint8_t mac[6], const uint8_t* data, int len, bool sealed) {
  int id = table_.findNode(mac);
  if (!id) return;
  CamNodeInfo info;
  Node& node = table_.nodeOf(id);
  CamPacketCheck check = camCheckNodeInfo(mac, data, len, table_.keyFor(&node), info, sealed);
  if (check == CAM_PACKET_INVALID) return;
  if (check == CAM_PACKET_BAD_SIGNATURE) return refuseSignature(id);
  // Played back, info could claim a long report interval and delay the node being missed. Once a paired node has sent
  // the hub's number, info without the current one is ignored.
  if (node.paired) {
    bool current = info.hasFresh && info.fresh && (info.fresh == node.fresh || info.fresh == node.freshBefore);
    if (info.hasFresh ? !current : node.info.sendsFresh) return;
  }
  info.sendsFresh = node.info.sendsFresh || (node.paired && info.hasFresh);
  // Asked to blink: the node sends its info straight after, with the number from the confirmation that asked.
  if (node.findAsked && node.findSent && info.hasFresh && info.fresh && info.fresh == node.findFresh) {
    node.findAsked = false;
    node.found = true;
    node.foundAt = millis_();
  }
  CamNodeInfo old = node.info;
  if (info.responseMs == S2O_RESPONSE_UNKNOWN) {
    info.responseMs = old.responseMs;
    info.sends = old.sends;
  }
  if (!info.hasExtras) info.lost = old.lost;  // said only to a hub that reads it, and kept
  // The first info after an alert says how long that alert took to reach the hub, and in how many sends.
  uint32_t now = millis_();
  if (node.alertTimeDue && now - node.alertAt < CAM_ALERT_TIME_DUE_MS && info.responseMs != S2O_RESPONSE_UNKNOWN) {
    for (int i = Node::ALERT_TIMES_KEPT - 1; i > 0; i--) node.alertTimes[i] = node.alertTimes[i - 1];
    node.alertTimes[0] = {now, info.responseMs, info.sends};
    if (node.alertTimeCount < Node::ALERT_TIMES_KEPT) node.alertTimeCount++;
  }
  node.alertTimeDue = false;
  node.info = info;
  const CamNodeImage* f = images_.forChip(info.chip);
  // Now running the image it was fetching, or back on its own after trying it: the update is over.
  if (f && (info.version == f->version || info.refused == f->number)) node.updating = false;
  // The node a firmware is tried on first runs it now: its day starts.
  time_t t = chip_->wallTime();
  if (f && f->pilot == camMacText(mac) && info.version == f->version && !f->pilotRan && t >= CAM_CLOCK_VALID_AFTER)
    images_.notePilotRan(info.chip, (uint32_t)t);
  if (info.takesSolar) noteSolar(id);
  if (info == old) return;
  if (info.longRange != old.longRange) radio_->espNowLongRange(mac, info.longRange);  // it now sends so, and hears so
  camWriteNodeFile(storage_, camMacText(mac), CamNodeFile{node.settings, info});
  bool known = !old.version.empty();  // otherwise this is the first the hub hears, and its restarts are old news
  if (known && info.restarts != old.restarts && camRestartIsFault(info.restart)) {
    for (int i = Node::FAULTS_KEPT - 1; i > 0; i--) node.faultsAt[i] = node.faultsAt[i - 1];
    node.faultsAt[0] = now;
    if (node.faults < Node::FAULTS_KEPT) node.faults++;
    nodeEvent(id, CAM_EVENT_NODE_FAULT, true);
  }
  // Alerts the node held when it lost power never reached the hub: what it saw went unrecorded, so it is sent.
  if (known && info.lost > old.lost) {
    node.lostAt = now;
    node.lostRecently = true;
    nodeEvent(id, CAM_EVENT_NODE_ALERTS_LOST, true);
  }
  // How an update the hub offered ended, so the history says what became of it. Only a failure is sent.
  if (known && f && info.version == f->version && old.version != f->version) {
    node.stoppedFor = 0;
    nodeEvent(id, CAM_EVENT_NODE_UPDATED, false);
  }
  if (known && f && info.refused == f->number && old.refused != f->number) nodeEvent(id, CAM_EVENT_NODE_UPDATE_UNDONE, true);
}
