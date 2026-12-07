// The API's system routes: Device Info, crash reports, pairing, the hub's details, time and schedule, restarts, keys,
// reset, pictures and backups.
#include "cam_hex.h"
#include "cam_web_server.h"
#include "cam_number.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "cam_auth.h"
#include "cam_backup.h"
#include "cam_pairing.h"
#include "monocypher.h"
#include "cam_frames.h"
#include "cam_net.h"
#include "cam_soap.h"
#include "cam_web.h"
#include "cam_server_internal.h"
#include "cam_web_checks.h"

// Sized for the sensors that exist, and empty when the hub is too short of memory to build it.
std::string CamWeb::espNowJson() {
  int known = table_.sensorCount();
  size_t room = (size_t)known * 900 + CamSensorTable::MAX_UNKNOWN * 120 + 8 * 120 + 256;  // the longest possible entries
  if (!roomFor(room)) return std::string();
  std::string out;
  out.reserve(room);
  CamJson j(out);
  j.object();
  radio_->espNowInfo(j);
  j.str("key", cfg_.espNowKey).array("nodes");
  uint32_t now = millis_();
  for (int id = 1; id <= alarm_.board().count(); id++) {
    if (!table_.slotOf(id).used) continue;
    const Health& h = table_.healthOf(id);
    std::string name = table_.slotName(id);
    const char* state = alarm_.board().active(id) ? "active" : h.silent ? "silent" : !h.heard ? "never" : "idle";
    j.object()
        .flag("low", h.lowBattery)
        .str("name", table_.slotOf(id).name)
        .str("node", name.substr(0, name.find('/')))
        .num("input", table_.slotOf(id).input);
    j.str("state", state).num("ago", h.heard, (now - h.heardAt) / 1000).num("battery", h.heard && h.battery != S2O_BATTERY_UNKNOWN, h.battery);
    j.num("rssi", h.rssi != 0, h.rssi)
        .num("counter", h.counterSeen, h.counter)
        .flag("weak", h.weak)
        .num("refused", h.refused)
        .str("refusal", h.refusal)
        .flag("paired", table_.nodeOf(id).paired);
    const Node& node = table_.nodeOf(id);
    const CamNodeInfo& info = node.info;
    j.num("every", info.everyS != 0, info.everyS)
        .num("silentAfter", table_.silentMsFor(id) / 1000)
        .flag("saving", info.saving)
        .str("sensor", info.sensor)
        .str("version", info.version);
    bool told = !info.version.empty();
    j.str("restart", told ? camRestartName(info.restart) : "")
        .num("restarts", told, info.restarts)
        .flag("restartFault", told && camRestartIsFault(info.restart));
    j.num("responseMs", info.responseMs != S2O_RESPONSE_UNKNOWN, info.responseMs)
        .str("chip", info.chip != S2O_CHIP_UNKNOWN ? camChipName(info.chip) : std::string());
    j.num("daysLeft", node.daysLeft >= 0, node.daysLeft).flag("sealed", node.sealed);
    long long muted = webhook_.mutedLeftS(id, now);
    j.num("muted_s", muted >= 0, muted);  // its messages muted from Telegram, for so long more
    j.num("faultsToday", alarm_.faultsToday(node)).num("sends", info.sends != 0, info.sends).num("lost", info.lost);
    j.num("longRange", node.settings.longRange).flag("inLongRange", info.longRange);
    j.flag("signalDropped", node.signalDropped).num("signalUsual", node.signalUsual != 0, node.signalUsual);
    j.flag("takesMore", info.takesMore).flag("testAsked", node.testAsked).num("testAgo", node.tested, (now - node.testAt) / 1000);
    j.flag("takesSolar", info.takesSolar);
    if (info.takesSolar) solarJson(j, id);
    // Its slowest alert of the past week, of the last few, with the sends it needed.
    const Node::AlertTime* slow = nullptr;
    int resent = 0;
    for (int i = 0; i < node.alertTimeCount; i++) {
      const Node::AlertTime& a = node.alertTimes[i];
      if (now - a.at >= CAM_ALERT_TIMES_MS) break;
      if (!slow || a.ms > slow->ms) slow = &a;
      resent += a.sends > 1;
    }
    j.num("slowestMs", slow != nullptr, slow ? slow->ms : 0).num("slowestSends", slow && slow->sends, slow ? slow->sends : 0);
    j.num("slowestAgo", slow != nullptr, slow ? (now - slow->at) / 1000 : 0).num("alertsResent", resent);
    int placing = alarm_.placingLeftS(node);
    j.num("placingS", placing > 0, placing).flag("finding", node.findAsked).num("foundAgo", node.found, (now - node.foundAt) / 1000);
    const CamNodeImage* image = nodes_.images().forChip(info.chip);
    std::string update = node.updating && node.updateSize ? "updating, " + std::to_string((uint64_t)node.updateOffset * 100 / node.updateSize) + "%"
                         : alarm_.updateReady(id)         ? "update ready"
                         : image && info.refused == image->number ? "update undone"
                                                                  : "";
    j.str("update", update);
    // How fast it goes, and how long it has to go; or how long it has got no further, which shows a stall.
    bool fetching = node.updating && node.updateSize && node.updateOffset > node.updateFrom;
    uint32_t took = now - node.updateBegan, still = now - node.updateMovedAt;
    uint32_t bps = fetching && took >= CAM_UPDATE_SPEED_AFTER_MS ? (uint32_t)((uint64_t)(node.updateOffset - node.updateFrom) * 1000 / took) : 0;
    j.num("updateBps", bps > 0, bps)
        .num("updateLeftS", bps > 0, bps ? (node.updateSize - node.updateOffset) / bps : 0)
        .num("updateStalledS", node.updating && node.updateSize && still >= CAM_UPDATE_STALLED_MS, still / 1000)
        .end();
  }
  j.end();
  time_t wall = chip_->wallTime();
  nodes_.images().json(j, wall >= CAM_CLOCK_VALID_AFTER ? (uint32_t)wall : 0, [&](const CamNodeImage& f) { return alarm_.pilotTrouble(f); });
  j.array("unknown");
  for (const UnknownSender& u : table_.unknown()) {
    if (!u.used || table_.findSlot(u.mac, u.input)) continue;  // added since it was last heard
    j.object()
        .str("mac", camMacText(u.mac))
        .num("input", u.input)
        .num("ago", (now - u.heardAt) / 1000)
        .num("rssi", u.rssi != 0, u.rssi)
        .num("messages", u.messages)
        .end();
  }
  j.finish();
  return out;
}

// A node that says its charging: its battery's and panel's voltage, its charging, its last fortnight, and its forecast.
void CamWeb::solarJson(CamJson& j, int id) {
  const CamSensorTable::Node& node = table_.nodeOf(id);
  const CamNodeInfo& info = node.info;
  const S2oHardware& hw = info.hardware;
  CamSolarForecast f = alarm_.solarForecast(id);
  const std::vector<CamWeatherDay>& weather = alarm_.weatherDays();
  int32_t today = alarm_.localDay(chip_->wallTime());
  j.object("solar");
  j.num("mv", info.millivolts != 0, info.millivolts).num("panelMv", info.panelMillivolts != 0, info.panelMillivolts);
  j.str("charge", camChargeName(info.charge)).flag("chargeWired", hw.chargePin != S2O_PIN_NONE || hw.fullPin != S2O_PIN_NONE);
  j.flag("weather", webhook_.weather().on()).flag("weatherRead", !weather.empty());
  j.num("learnt", f.learnt).num("needed", CAM_SOLAR_LEARN_DAYS).flag("ready", f.ready);
  j.num("useTenths", f.usePerDayTenths >= 0, f.usePerDayTenths).num("gainCenti", f.gainPerMjCenti >= 0, f.gainPerMjCenti);
  j.num("fullFromCentiMj", f.fullFromCentiMj >= 0, f.fullFromCentiMj).num("withoutSun", f.daysWithoutSun >= 0, f.daysWithoutSun);
  j.str("lowDate", f.lowDay != 0, f.lowDay ? camDateText(f.lowDay) : std::string()).num("missed", f.missed).flag("notCharging", f.notCharging);
  j.flag("lowLogged", node.solarLow).flag("notChargingLogged", node.notCharging);
  j.array("ahead");
  for (const CamSolarForecast::Day& d : f.days) j.object().str("date", camDateText(d.day)).num("centiMj", d.centiMj).num("percent", d.percent).end();
  j.end().array("past");
  for (const CamSolarDay& d : node.solarDays) {
    if (d.day < today - 14) continue;
    const CamWeatherDay* w = camWeatherOn(weather, d.day);
    j.object().str("date", camDateText(d.day)).num("low", d.low).num("high", d.high).num("last", d.last);
    j.num("chargeMin", d.chargeMin).num("fullMin", d.fullMin).num("seenMin", d.seenMin).num("centiMj", w && w->centiMj >= 0, w ? w->centiMj : 0);
    j.flag("today", d.day == today).end();
  }
  j.end().end();
}

void CamWeb::getDevice(const ApiRequest& r) {
  HttpConn& c = r.c;
  int known = table_.sensorCount();
  uint32_t used = 0, total = 0;
  chip_->storageUsage(used, total);
  c.out = jsonOk(jsonObject([&](CamJson& j) {
    j.array("rows");
    chip_->deviceRows(j);
    auto row = [&](const char* label, const std::string& value) { j.array().str(label).str(value).end(); };
    row("Picture storage", std::to_string(used / 1024) + " KB used of " + std::to_string(total / 1024) + " KB");
    row("Sensors", std::to_string(known));
    row("Video streams open", std::to_string(video_.streamCount()));
    row("Event subscribers", std::to_string(events_.subs().count()));
    if (alarm_.log().saveFailed()) row("Event history", "Could not be saved; storage may be full");
    j.end().num("crash", chip_->crashSize());
  }));
}

// CamHealthHistory::hours; apart from /api/device, as it is larger and changes slowly.
void CamWeb::getHealthHistory(const ApiRequest& r) {
  r.c.out = jsonOk(jsonObject([&](CamJson& j) {
    j.array("hours");
    health_.hours(j);
    j.end();
  }));
}

// The crash report, read from flash 1 KB at a time, because it can be larger than any free block.
void CamWeb::getCrash(const ApiRequest& r) {
  HttpConn& c = r.c;
  size_t size = chip_->crashSize();
  if (!size) {
    c.out = jsonFail(404, "no crash report is saved");
  } else {
    c.out = httpHead(200, "application/octet-stream", size, "Content-Disposition: attachment; filename=\"hub-crash.bin\"\r\n");
    c.pull = &crashReader_;
    c.staticLen = size;
  }
}

void CamWeb::postCrashDelete(const ApiRequest& r) {
  HttpConn& c = r.c;
  c.out = saved(chip_->crashDelete(), "could not delete the crash report");
}

void CamWeb::getEspnow(const ApiRequest& r) {
  HttpConn& c = r.c;
  c.body = espNowJson();
  if (c.body.empty())
    c.out = jsonFail(507, "the hub is short of memory; try again");
  else
    sendBody(c, JSON_TYPE, c.body.data(), c.body.size());
}

void CamWeb::getInfo(const ApiRequest& r) {
  HttpConn& c = r.c;
  c.out = jsonOk(jsonObject([&](CamJson& j) {
    j.array("unsupported");
    for (const std::string& seen : unsupported_)
      if (!seen.empty()) j.str(seen);
    j.end()
        .str("token", cfg_.sensorToken)
        .flag("onvifLogin", !onvifPassword_.empty())
        .str("ip", localIp_())
        .str("name", cfg_.hostName)
        .str("setupName", cfg_.setupName)
        .str("version", cfg_.firmwareVersion)
        .str("board", cfg_.board)
        .num("pictureFrames", video_.framesHeld());
    j.num("onvifPort", cfg_.onvifPort)
        .num("webPort", cfg_.webPort)
        .num("rtspPort", cfg_.rtspPort)
        .num("streams", video_.streamCount())
        .num("subscribers", events_.subs().count());
    j.str("serial", cfg_.serial)
        .flag("password", !webPassword_.empty())
        .str("hosts", extraHosts_)
        .num("onvifRepeats", onvifRepeats_)
        .num("onvifLogins", onvifLogins_)
        .num("onvifCountSince", (long long)onvifSince_)
        .flag("armed", alarm_.armed());
  }));
}

void CamWeb::getTime(const ApiRequest& r) {
  HttpConn& c = r.c;
  c.out = jsonOk(jsonObject([&](CamJson& j) { chip_->timeInfo(j); }));
}

void CamWeb::postTime(const ApiRequest& r) {
  HttpConn& c = r.c;
  std::string epochText = r.field("epoch");
  CamTime t;
  t.ntp = r.field("mode") != "manual";
  t.server = r.field("server");
  long long offset = 0, dst = 0, epoch = 0;
  bool ok = camSettingNumber("net.tzoff", r.field("offset"), offset) && camSettingNumber("net.tzdst", r.field("dst"), dst);
  if (t.ntp)
    ok = ok && validNtpServer(t.server);
  else
    ok = ok && (t.server.empty() || validNtpServer(t.server)) &&
         (epochText.empty() || (wholeNumber(epochText, epoch) && epoch > (long long)CAM_CLOCK_VALID_AFTER && epoch < 4102444800LL));
  if (!ok) {
    c.out = jsonFail(400, "check the timezone, the NTP server name and the date and time");
  } else {
    t.offsetMinutes = (int)offset;
    t.dst = (int)dst;
    t.epoch = epoch;
    c.out = saved(chip_->timeSave(t), "could not save the time settings");
  }
}

void CamWeb::getSchedule(const ApiRequest& r) {
  HttpConn& c = r.c;
  c.out = jsonOk(jsonObject([&](CamJson& j) { j.flag("on", schedule_.on).num("day", schedule_.day).num("minute", schedule_.minute); }));
}

void CamWeb::postSchedule(const ApiRequest& r) {
  HttpConn& c = r.c;
  long long day = 0, minute = 0;
  if (!camSettingNumber("net.rbday", r.field("day"), day) || !camSettingNumber("net.rbmin", r.field("minute"), minute)) {
    c.out = jsonFail(400, "check the day and the time");
  } else {
    CamSchedule s;
    s.on = r.field("on") == "1";
    s.day = (int)day;
    s.minute = (int)minute;
    bool ok = store_->scheduleSave(s);
    if (ok) schedule_ = s;
    c.out = saved(ok, "could not save the schedule");
  }
}

// The status LEDs: where they are, and the pins this board can spare for them.
void CamWeb::getLeds(const ApiRequest& r) {
  HttpConn& c = r.c;
  CamPinList pins = camLedPinChoices(cfg_.board), rgbPins = camRgbPinChoices(cfg_.board);
  c.out = jsonOk(jsonObject([&](CamJson& j) {
    j.num("green", leds_.green).num("red", leds_.red).num("rgb", leds_.rgb).flag("lowOn", leds_.lowOn).array("pins");
    for (int i = 0; i < pins.count; i++) j.num(pins.pins[i]);
    j.end().array("rgbPins");
    for (int i = 0; i < rgbPins.count; i++) j.num(rgbPins.pins[i]);
    j.end();
  }));
}

void CamWeb::postLeds(const ApiRequest& r) {
  HttpConn& c = r.c;
  CamLedPins p;
  auto pin = [&](const char* name, int& out, bool (*allowed)(const std::string&, int)) {
    long long v = 0;
    if (!camNumber(r.field(name), v) || v < -1 || v > 255 || (v != -1 && !allowed(cfg_.board, (int)v))) return false;
    out = (int)v;
    return true;
  };
  // An RGB LED left out of the request is none.
  bool rgbOk = r.field("rgb").empty() || pin("rgb", p.rgb, camRgbPinAllowed);
  if (!pin("green", p.green, camLedPinAllowed) || !pin("red", p.red, camLedPinAllowed) || !rgbOk) {
    c.out = jsonFail(400, "choose each LED's pin from the list");
  } else if (p.green >= 0 && p.green == p.red) {
    c.out = jsonFail(400, "the two LEDs need different pins");
  } else if (p.rgb >= 0 && (p.rgb == p.green || p.rgb == p.red)) {
    c.out = jsonFail(400, "the RGB LED needs a pin of its own");
  } else {
    p.lowOn = r.field("lowOn") == "1";
    bool ok = store_->ledsSave(p);
    if (ok) leds_ = p;
    c.out = saved(ok, "could not save the LED pins");
  }
}

// Lights one LED alone for 3 seconds, so its wiring can be checked from the page; the RGB LED red, green, then blue.
void CamWeb::postLedsTest(const ApiRequest& r) {
  HttpConn& c = r.c;
  std::string led = r.field("led");
  int which = led == "red" ? 2 : led == "rgb" ? 3 : 1;
  if ((which == 1 ? leds_.green : which == 2 ? leds_.red : leds_.rgb) < 0) {
    c.out = jsonFail(400, "save a pin for that LED first");
  } else {
    ledTesting_ = which;
    ledTestAt_ = millis_();
    ledTestFromFirst_ = false;
    ledTestStepMs_ = 1000;
    c.out = jsonOk(JSON_OK);
  }
}

void CamWeb::ledTest(uint32_t now, CamLeds& l) {
  if (!ledTesting_) return;
  if (ledTestFromFirst_) {
    ledTestAt_ = now;
    ledTestFromFirst_ = false;
  }
  if (now - ledTestAt_ >= 3 * ledTestStepMs_) {
    ledTesting_ = 0;
    return;
  }
  uint32_t second = (now - ledTestAt_) / ledTestStepMs_;  // which of the three steps
  l.green = ledTesting_ == 1 || (ledTesting_ == 3 && second == 1);
  l.red = ledTesting_ == 2 || (ledTesting_ == 3 && second == 0);
  l.blue = ledTesting_ == 3 && second == 2;
}

void CamWeb::radioTest(const ApiRequest& r) {
  HttpConn& c = r.c;
  if (!radio_->hasRadioTest()) {
    c.out = jsonFail(404, "this board has no radio test");
  } else {
    bool ok = true;
    std::string body = jsonObject([&](CamJson& j) { ok = radio_->radioTest(r.method == "POST", j); });
    c.out = ok ? jsonOk(body) : jsonFail(409, "the test is running already, or the hub is off its Wi-Fi network");
  }
}

void CamWeb::postReboot(const ApiRequest& r) {
  HttpConn& c = r.c;
  c.out = saved(chip_->maintenance("reboot"), "could not do that");
}

void CamWeb::postReset(const ApiRequest& r) {
  HttpConn& c = r.c;
  if (r.field("confirm") != "yes")
    c.out = jsonFail(400, "not confirmed");  // erases Wi-Fi and every setting, so a stray request must not do it
  else
    c.out = saved(chip_->maintenance("reset"), "could not do that");
}

void CamWeb::postNewkeys(const ApiRequest& r) {
  HttpConn& c = r.c;
  // Every node and HTTP sensor stops being heard until set up again, so a stray request must not do it.
  if (r.field("confirm") != "yes")
    c.out = jsonFail(400, "not confirmed");
  else
    c.out = saved(chip_->maintenance("newkeys"), "could not do that");
}

// Every event deleted, as during development; its first event then says so, so it never goes unseen.
void CamWeb::postHistoryClear(const ApiRequest& r) {
  HttpConn& c = r.c;
  if (r.field("confirm") != "yes")
    c.out = jsonFail(400, "not confirmed");  // the history is the record of what happened, so a stray request must not do it
  else
    c.out = saved(alarm_.clearHistory("the web page"), "could not clear the history; storage refused it");
}

void CamWeb::getAlerts(const ApiRequest& r) {
  HttpConn& c = r.c;
  c.out = jsonOk(jsonObject([&](CamJson& j) { j.flag("alarm", alarm_.healthAlarm()); }));
}

void CamWeb::postAlerts(const ApiRequest& r) {
  HttpConn& c = r.c;
  bool on = r.field("alarm") == "1", ok = store_->healthSave(on);
  if (ok) alarm_.setHealthAlarm(on);
  c.out = saved(ok, "could not save the setting");
}

// ---- the settings backup, sealed with a passphrase: see cam_backup.h ----

// Each paired node's key, from its pairing.txt, which a full backup leaves out so the key is only ever sealed.
std::string CamWeb::pairingLines() const {
  std::string out;
  std::vector<CamFsEntry> folders;
  if (!storage_.list("", folders)) return out;
  for (const CamFsEntry& f : folders) {
    std::string text;
    uint8_t mac[6], pub[S2O_X25519_LEN], key[S2O_NODE_KEY_LEN];
    if (!f.dir || !camParseMac(f.name, mac) || !storage_.readFile(f.name + "/pairing.txt", text, 512) || !camParsePairing(text, pub, key)) continue;
    out += "pairing." + f.name + "=" + camHex(pub, sizeof(pub)) + "," + camHex(key, sizeof(key)) + "\n";
    crypto_wipe(key, sizeof(key));
  }
  return out;
}

static void wipe(std::string& s) {
  if (!s.empty()) crypto_wipe(&s[0], s.size());
}

// The key and salt come from the page, which works the key out from the passphrase: see cam_backup.h.
void CamWeb::postBackup(const ApiRequest& r) {
  HttpConn& c = r.c;
  uint8_t key[CAM_BACKUP_KEY], salt[CAM_BACKUP_SALT];
  uint32_t rounds = 0;
  if (!camBackupKeyFrom(r.field("key"), key) || !camBackupSaltFrom(r.field("salt"), salt) || !camNumber(r.field("rounds"), rounds) ||
      !camBackupRoundsValid(rounds)) {
    c.out = jsonFail(400, "a backup is sealed with a key from the page; reload the page and try again");
    return;
  }
  uint8_t random[24];  // the nonce
  for (size_t i = 0; i < sizeof(random); i += 4) {
    uint32_t x = 0;
    if (!chip_->random32(x)) {
      c.out = jsonFail(500, "this hub has no source of random numbers to seal a backup with");
      return;
    }
    memcpy(random + i, &x, 4);
  }
  std::string plain = store_->backupText() + pairingLines();
  // The cameras and their logins, from cameras.txt, which only this sealed backup carries.
  std::string cameras = cameras_.fileText(), line;
  for (size_t at = 0; camNextLine(cameras, at, line);) plain += "cameras." + line + "\n";
  wipe(cameras);
  wipe(line);
  std::string sealed = camSealBackup(plain, key, salt, rounds, random);
  wipe(plain);
  crypto_wipe(key, sizeof(key));
  // Noted, so the Overview asks again after a month or a new pairing (the hub knows only that it was sent).
  time_t now = chip_->wallTime();
  if (now >= CAM_CLOCK_VALID_AFTER && store_->backupNoted((int64_t)now, pairedNodes())) {
    backupAt_ = now;
    backupPaired_ = pairedNodes();
  }
  reply(c, 200, "text/plain", std::move(sealed), "Cache-Control: no-store\r\n");
}

int CamWeb::pairedNodes() const {
  int n = 0;
  for (int i = 1; i <= CAM_MAX_SENSORS; i++) n += table_.nodeAt(i).used && table_.nodeAt(i).paired;
  return n;
}

// A sealed backup, with the key from its passphrase in the X-Backup-Key header (hex).
void CamWeb::postRestore(const ApiRequest& r) {
  HttpConn& c = r.c;
  std::string text(r.body, r.bodyLen), settings, cameras;
  std::vector<std::pair<std::string, std::string>> pairings;  // each node's folder, and its pairing.txt
  if (!camBackupIsSealed(text)) {
    c.out = jsonFail(400, "that is not a sealed backup from this hub, so nothing was changed");
    return;
  }
  std::string plain;
  uint8_t key[CAM_BACKUP_KEY];
  bool opened = camBackupKeyFrom(headerValue(r.headers, "x-backup-key"), key) && camOpenBackup(text, key, plain);
  crypto_wipe(key, sizeof(key));
  if (!opened) {
    c.out = jsonFail(400, "could not open that backup: the passphrase is wrong, or the file is damaged");
    return;
  }
  std::string line;
  for (size_t at = 0; camNextLine(plain, at, line);) {
    if (line.compare(0, 8, "cameras.") == 0) {
      cameras += line.substr(8) + "\n";
      wipe(line);
      continue;
    }
    if (line.compare(0, 8, "pairing.") != 0) {
      settings += line + "\n";
      continue;
    }
    size_t eq = line.find('='), comma = line.find(',');
    uint8_t mac[6], pub[S2O_X25519_LEN], nodeKey[S2O_NODE_KEY_LEN];
    std::string folder = eq == std::string::npos ? "" : line.substr(8, eq - 8);
    if (comma == std::string::npos || comma < eq || !camParseMac(folder, mac) ||
        !camParseHex(line.substr(eq + 1, comma - eq - 1), pub, sizeof(pub)) || !camParseHex(line.substr(comma + 1), nodeKey, sizeof(nodeKey))) {
      crypto_wipe(nodeKey, sizeof(nodeKey));
      wipe(line);
      wipe(plain);
      c.out = jsonFail(400, "could not restore that file: it is damaged");
      return;
    }
    pairings.push_back({folder, camPairingText(pub, nodeKey)});
    crypto_wipe(nodeKey, sizeof(nodeKey));
    wipe(line);
  }
  wipe(plain);
  // The settings first: a backup they are refused from changes nothing.
  bool ok = store_->restoreText(settings);
  wipe(settings);
  for (size_t i = 0; ok && i < pairings.size(); i++) {
    ok = storage_.writeFile(pairings[i].first + "/pairing.txt", pairings[i].second.data(), pairings[i].second.size());
    wipe(pairings[i].second);
  }
  if (ok && !cameras.empty()) ok = cameras_.restore(cameras);
  wipe(cameras);
  if (!pairings.empty()) alarm_.rescan();
  c.out = ok ? jsonOk(JSON_OK) : jsonFail(400, "could not restore that file: it is damaged, or the hub's settings storage is full");
}
