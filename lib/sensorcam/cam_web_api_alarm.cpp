// The API's alarm routes: sensor and node settings, walk test, arming, test alerts, the Overview and the history.
#include "cam_web_server.h"
#include "cam_number.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <algorithm>
#include "cam_auth.h"
#include "cam_frames.h"
#include "cam_net.h"
#include "cam_node_files.h"
#include "cam_soap.h"
#include "cam_web.h"
#include "cam_server_internal.h"
#include "cam_web_checks.h"

// ---- the Timeline: the path someone took, on the floor plan ----

bool CamWeb::timelineSpan(HttpConn& c, const std::string& fromText, const std::string& toText, time_t most, time_t& from, time_t& to) {
  long long f = 0, t = 0;
  if (chip_->wallTime() < CAM_CLOCK_VALID_AFTER) {
    c.out = jsonFail(503, "the hub's clock is not set yet, so it cannot tell which times those are; try again");
  } else if (!camNumberIn(fromText, (long long)CAM_CLOCK_VALID_AFTER, 4102444800LL, f) ||
             !camNumberIn(toText, (long long)CAM_CLOCK_VALID_AFTER, 4102444800LL, t) || t < f) {
    c.out = jsonFail(400, "from and to are needed, in seconds since 1970, from no later than to");
  } else if (t - f > (long long)most) {
    c.out = most > 86400 ? jsonFail(400, "that span is too long: at most 7 days") : jsonFail(400, "that span is too long: at most 6 hours");
  } else {
    from = (time_t)f;
    to = (time_t)t;
    return true;
  }
  return false;
}

// The activations that happened from ?from= to ?to=: read a few records a pass, so the page asks again until it is
// no longer "reading". Another span asked for meanwhile starts over.
void CamWeb::getTimeline(const ApiRequest& r) {
  HttpConn& c = r.c;
  time_t from = 0, to = 0;
  if (!timelineSpan(c, queryParam(r.target, "from"), queryParam(r.target, "to"), CamTimeline::SPAN_MOST, from, to)) return;
  timeline_.ask(alarm_.log(), from, to);
  std::vector<CamTimeline::Sensor> sensors;
  for (int id = 1; id <= CAM_MAX_SENSORS; id++) {
    if (!table_.slotOf(id).used) continue;
    CamTimeline::Sensor s;
    s.key = table_.slotName(id);
    s.silentNow = table_.healthOf(id).silent;
    s.silentS = table_.silentMsFor(id) / 1000;
    sensors.push_back(s);
  }
  reply(c, 200, JSON_TYPE, timeline_.json(sensors));
}

// What the NVR has over a span: the recordings of channels (as "6,12") and its log's motion, read once the hub's other
// work with the NVR and the cameras allows; GET /api/timeline/nvr says how it went.
void CamWeb::postTimelineNvr(const ApiRequest& r) {
  HttpConn& c = r.c;
  time_t from = 0, to = 0;
  if (!timelineSpan(c, r.field("from"), r.field("to"), CamCameras::LOOK_SPAN_MOST, from, to)) return;
  std::vector<int> channels;
  std::string list = r.field("channels");
  size_t at = 0;
  while (at < list.size()) {
    size_t comma = list.find(',', at);
    if (comma == std::string::npos) comma = list.size();
    int channel = 0;
    if (!camNumberIn(list.substr(at, comma - at), 1, 64, channel) || channels.size() >= 16) {
      c.out = jsonFail(400, "channels: up to 16 of the NVR's channel numbers, 1 to 64, separated by commas");
      return;
    }
    if (std::find(channels.begin(), channels.end(), channel) == channels.end()) channels.push_back(channel);
    at = comma + 1;
  }
  if (events_.nvrIp().empty())
    c.out = jsonFail(400, "save the NVR's address first");
  else if (!cameras_.startNvrLook(events_.nvrIp(), from, to, channels, millis_()))
    c.out = jsonFail(409, "the hub is busy with the cameras; try again in a moment");
  else
    c.out = jsonOk(JSON_OK);
}

void CamWeb::getTimelineNvr(const ApiRequest& r) { reply(r.c, 200, JSON_TYPE, cameras_.nvrLookJson()); }

void CamWeb::getEvents(const ApiRequest& r) {
  HttpConn& c = r.c;
  // Asked every 3 seconds: an unchanged list is a 304 by its ETag.
  std::string tag = eventsTag();
  if (headerValue(r.headers, "if-none-match") == tag) {
    c.out = "HTTP/1.1 304 Not Modified\r\nETag: " + tag + "\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n";
  } else {
    bool whole = true;
    std::string list = eventsJson(&whole);  // a list trimmed for lack of memory gets no tag, so it is asked for again
    reply(c, 200, JSON_TYPE, std::move(list), whole ? "ETag: " + tag + "\r\nCache-Control: no-cache\r\n" : "Cache-Control: no-store\r\n");
  }
}

// A sensor's own settings, or its name alone (name, with no other field): each kept with the other in its sensor.txt.
void CamWeb::postSensorSettings(const ApiRequest& r) {
  HttpConn& c = r.c;
  std::string path = queryParam(r.target, "path");
  if (r.has("name") && !r.has("hold") && !r.has("zone") && !r.has("from")) {
    std::string name = r.field("name");
    while (!name.empty() && name.back() == ' ') name.pop_back();
    CamSensorFile f = camReadSensorFile(storage_, path);
    f.name = name;
    if (!table_.slotForPath(path))
      c.out = jsonFail(404, "no such sensor");
    else if (!camValidName(name))
      c.out = jsonFail(400, "the name must be up to 64 characters, on one line");
    else {
      bool ok = camWriteSensorFile(storage_, path, f);
      alarm_.rescan();
      c.out = saved(ok, "could not save the name; storage may be full");
    }
    return;
  }
  std::string hold = r.field("hold"), from = r.field("from"), to = r.field("to"), zone = r.field("zone"), camera = r.field("camera"),
              stream = r.field("stream");
  bool sensor = table_.slotForPath(path) != 0;
  CamSensorSettings s;
  std::string text = (hold.empty() ? "" : "hold=" + hold + "\n") + (from.empty() && to.empty() ? "" : "quiet=" + from + "-" + to + "\n") +
                     (zone.empty() ? "" : "zone=" + zone + "\n") + (stream.empty() ? "" : "stream=" + stream + "\n");
  if (!sensor) {
    c.out = jsonFail(404, "no such sensor");
  } else if (!camera.empty() && !camValidCamera(camera)) {  // checked here, as a line break in it would start a line of its own
    c.out = jsonFail(400, "the camera's name must be up to 32 characters, on one line");
  } else if (!camParseSensorSettings(text + (camera.empty() ? "" : "camera=" + camera + "\n"), s)) {
    c.out = jsonFail(
        400,
        "the hold must be 1 to 3600 seconds, quiet hours need a different start and end, the zone interior or perimeter, the stream main or sub");
  } else {
    CamSensorFile f = camReadSensorFile(storage_, path);  // its name stays
    f.settings = s;
    bool ok = camWriteSensorFile(storage_, path, f);
    alarm_.rescan();
    c.out = saved(ok, "could not save the settings; storage may be full");
  }
}

void CamWeb::postNodeSettings(const ApiRequest& r) {
  HttpConn& c = r.c;
  std::string path = queryParam(r.target, "path"), text;
  for (const char* key : {"late", "silent", "every", "repeat"}) {
    std::string value = r.field(key);
    if (!value.empty()) text += std::string(key) + "=" + value + "\n";
  }
  std::string lr = r.field("longRange");  // 0 off, 1 always, 2 by itself while the usual mode struggles
  if (lr == "1" || lr == "2") text += "lr=" + lr + "\n";
  CamNodeSettings s;
  if (camClassifyPath(path) != CAM_PATH_NODE || !storage_.exists(path)) {
    c.out = jsonFail(404, "no such node");
  } else if (!camParseNodeSettings(text, s)) {
    c.out = jsonFail(
        400,
        "the past-event time must be 1 to 86400 seconds, the silent time 60 to 604800, the report time 60 to 86400, and the repeat time 1 to 60");
  } else {
    // The hardware set on the page, and what the node said, stay: before, saving these lost the hardware.
    CamNodeFile f = camReadNodeFile(storage_, path);
    s.hwSet = f.settings.hwSet;
    s.hw = f.settings.hw;
    s.hwOk = f.settings.hwOk;
    f.settings = s;
    bool ok = camWriteNodeFile(storage_, path, f);
    alarm_.rescan();
    c.out = saved(ok, "could not save the setting; storage may be full");
  }
}

// A node's hardware: checked against its chip and numbered past both the last set and what it runs, so it fetches it.
void CamWeb::postNodeHardware(const ApiRequest& r) {
  HttpConn& c = r.c;
  std::string path = queryParam(r.target, "path");
  uint8_t mac[6];
  if (camClassifyPath(path) != CAM_PATH_NODE || !storage_.exists(path) || !camParseMac(path, mac)) {
    c.out = jsonFail(404, "no such node");
    return;
  }
  CamNodeFile file = camReadNodeFile(storage_, path);
  CamNodeSettings& s = file.settings;
  auto pin = [&](const char* key, uint8_t& out) {
    std::string v = r.field(key);
    uint8_t n = 0;
    if (v.empty())
      out = S2O_PIN_NONE;
    else if (camNumberIn(v, (uint8_t)0, (uint8_t)48, n))
      out = n;
    else
      return false;
    return true;
  };
  S2oHardware hw;
  uint8_t sensor = 0, cell = 0, sensor2 = S2O_SENSOR_NONE;
  bool parsed = camNumber(r.field("sensor"), sensor) && camNumber(r.field("cell"), cell) && pin("sensorPin", hw.sensorPin) &&
                pin("tamperPin", hw.tamperPin) && pin("batteryPin", hw.batteryPin) && pin("sensor2Pin", hw.sensor2Pin) &&
                pin("chargePin", hw.chargePin) && pin("fullPin", hw.fullPin) && pin("panelPin", hw.panelPin) &&
                (r.field("sensor2").empty() || camNumber(r.field("sensor2"), sensor2));
  hw.sensor = sensor;
  hw.cell = cell;
  hw.sensor2 = sensor2;
  int id = table_.findNode(mac);
  const CamNodeInfo* info = id ? &table_.nodeOf(id).info : nullptr;
  const char* why = nullptr;
  if (!parsed) {
    c.out = jsonFail(400, "give the sensor, its pin, and the tamper switch's and battery's pins, empty for none, and the battery's kind");
  } else if (hw.sensor2 != S2O_SENSOR_NONE && !(info && info->takesMore)) {
    c.out = jsonFail(409, "this node's firmware runs one sensor: update it to v0.6.0 or later for a second");
  } else if ((hw.chargePin != S2O_PIN_NONE || hw.fullPin != S2O_PIN_NONE || hw.panelPin != S2O_PIN_NONE) && !(info && info->takesSolar)) {
    c.out = jsonFail(409, "this node's firmware cannot read a solar charger: update it first");
  } else if (!s2oHardwareValid(hw, info ? info->chip : S2O_CHIP_UNKNOWN, &why)) {
    c.out = jsonFail(400, why);
  } else {
    uint32_t last = s.hwSet ? s.hw.number : 0, runs = info && info->hasHardware ? info->hardware.number : 0;
    hw.number = (last > runs ? last : runs) + 1;
    s.hwSet = true;
    s.hw = hw;
    bool ok = camWriteNodeFile(storage_, path, file);
    // A tamper switch is input 2, which needs a folder or its alerts are refused as unknown.
    if (ok && hw.tamperPin != S2O_PIN_NONE) ok = storage_.makeDirs(path + "/2");
    if (ok && hw.sensor2 != S2O_SENSOR_NONE) ok = storage_.makeDirs(path + "/3");  // likewise a second sensor, its input 3
    alarm_.rescan();
    c.out = saved(ok, "could not save the setting; storage may be full");
  }
}

// The node's built-in hardware kept as what is wired, as the page's Keep this: nothing is sent to the node.
void CamWeb::postNodeHardwareKeep(const ApiRequest& r) {
  HttpConn& c = r.c;
  std::string path = queryParam(r.target, "path");
  if (camClassifyPath(path) != CAM_PATH_NODE || !storage_.exists(path)) {
    c.out = jsonFail(404, "no such node");
    return;
  }
  CamNodeFile f = camReadNodeFile(storage_, path);
  f.settings.hwOk = true;
  bool ok = camWriteNodeFile(storage_, path, f);
  alarm_.rescan();
  c.out = saved(ok, "could not save the setting; storage may be full");
}

void CamWeb::postWalkTest(const ApiRequest& r) {
  HttpConn& c = r.c;
  uint8_t mac[6];
  time_t t = chip_->wallTime();
  bool stop = r.field("stop") == "1";
  if (!r.node(mac) || !table_.findNode(mac)) {
    c.out = jsonFail(404, "no such node");
  } else if (t < CAM_CLOCK_VALID_AFTER) {
    c.out = jsonFail(409, "the hub's clock is not set yet, and the node needs it to know when the walk test ends");
  } else {
    alarm_.setWalkTest(mac, stop ? 0 : (uint32_t)t + CAM_WALK_TEST_S);
    c.out = jsonOk(JSON_OK);
  }
}

// Placing a node: for 5 minutes it reports every 2 s, so its page shows the signal where it is held. stop=1 ends it.
void CamWeb::postPlaceNode(const ApiRequest& r) {
  uint8_t mac[6];
  r.c.out = r.node(mac) && alarm_.setPlacing(mac, r.field("stop") != "1") ? jsonOk(JSON_OK) : jsonFail(404, "no such node");
}

// Finding a node: it blinks at its next report. stop=1 takes the ask back.
void CamWeb::postFindNode(const ApiRequest& r) {
  uint8_t mac[6];
  r.c.out = r.node(mac) && alarm_.setFinding(mac, r.field("stop") != "1") ? jsonOk(JSON_OK) : jsonFail(404, "no such node");
}

void CamWeb::getArm(const ApiRequest& r) {
  HttpConn& c = r.c;
  long long left = alarm_.disarmSecondsLeft(millis_());
  bool timed = !alarm_.armed() && alarm_.disarmedUntil();
  c.out = jsonOk(jsonObject([&](CamJson& j) {
    j.flag("armed", alarm_.armed()).str("mode", camArmModeName(alarm_.armMode()));
    j.flag("timed", timed).num("left_s", left >= 0, left).num("rearm", alarm_.rearmMinutes());
  }));
}

void CamWeb::postArm(const ApiRequest& r) {
  HttpConn& c = r.c;
  std::string mode = r.field("mode"), forText = r.field("for");
  long long minutes = alarm_.rearmMinutes();
  if (mode != "away" && mode != "home" && mode != "disarmed") {
    c.out = jsonFail(400, "mode must be away, home or disarmed");
  } else if (!forText.empty() && (!wholeNumber(forText, minutes) || minutes < 0 || minutes > CAM_MAX_DISARM_MINUTES)) {
    c.out = jsonFail(400, "a disarm lasts 0 to 10080 minutes");
  } else {
    CamArmMode m = mode == "away" ? CAM_ARMED_AWAY : mode == "home" ? CAM_ARMED_HOME : CAM_DISARMED;
    c.out = saved(alarm_.setArmMode(m, "the web page", (uint32_t)minutes), "could not save the setting");
  }
}

// A test alert from the hub at once, or with from=node from the node at its next report (v0.6.0 on); stop=1 cancels it.
void CamWeb::postTestAlert(const ApiRequest& r) {
  HttpConn& c = r.c;
  std::string path = queryParam(r.target, "path");
  if (queryParam(r.target, "from") != "node" && r.field("from") != "node") {
    c.out = alarm_.testAlert(table_.slotForPath(path)) ? jsonOk(JSON_OK) : jsonFail(404, "no such sensor");
    return;
  }
  uint8_t mac[6];
  int id = camParseMac(path.substr(0, path.find('/')), mac) ? table_.findNode(mac) : 0;
  if (!id)
    c.out = jsonFail(404, "no such node");
  else if (!table_.nodeOf(id).info.takesMore)
    c.out = jsonFail(409, "this node's firmware is from before tests from the node: update it to v0.6.0 or later");
  else
    c.out = alarm_.setNodeTest(mac, r.field("stop") != "1") ? jsonOk(JSON_OK) : jsonFail(404, "no such node");
}

// The alerts waiting for the NVR, dropped: for test alerts it was away for, which it would otherwise record as past events.
// A sensor's messages on again, muted from Telegram: sensor is its folder, as "AA-BB-CC-DD-EE-FF/1".
void CamWeb::postUnmute(const ApiRequest& r) {
  HttpConn& c = r.c;
  std::string sensor = r.field("sensor");
  int id = 0;
  for (int k = 1; k <= alarm_.board().count() && !id; k++)
    if (table_.slotOf(k).used && table_.slotName(k) == sensor) id = k;
  if (!id) {
    c.out = jsonFail(404, "no such sensor");
  } else {
    if (webhook_.unmute(id)) alarm_.sensorNote(id, CAM_EVENT_UNMUTED);
    c.out = jsonOk(JSON_OK);
  }
}

void CamWeb::postWaitingClear(const ApiRequest& r) {
  HttpConn& c = r.c;
  int n = alarm_.clearWaiting();
  if (n < 0)
    c.out = jsonFail(409, "an alert is on; clear the waiting ones once it is over");
  else
    c.out = jsonOk(jsonObject([&](CamJson& j) { j.num("cleared", n); }));
}

void CamWeb::getOverview(const ApiRequest& r) {
  HttpConn& c = r.c;
  reply(c, 200, JSON_TYPE, overviewJson(millis_()));
}

void CamWeb::postArmRearm(const ApiRequest& r) {
  HttpConn& c = r.c;
  long long minutes = -1;
  if (!camSettingNumber("net.rearm", r.field("minutes"), minutes)) {
    c.out = jsonFail(400, "a disarm lasts 0 to 10080 minutes");
  } else {
    bool ok = store_->rearmSave((uint32_t)minutes);
    if (ok) alarm_.setRearmMinutes((uint32_t)minutes);
    c.out = saved(ok, "could not save the setting");
  }
}

// The full history, read from storage 1 KB at a time, because it is far larger than any free block.
void CamWeb::getEventsCsv(const ApiRequest& r) {
  HttpConn& c = r.c;
  // ?sensor=AA-BB-CC-DD-EE-01/1&days=7: one sensor's, or the hub's, over the last days, as each sensor's page shows.
  std::string sensor = queryParam(r.target, "sensor"), daysText = queryParam(r.target, "days");
  int days = 0;
  if (!daysText.empty() && !camNumberIn(daysText, 1, 3650, days)) {
    c.out = jsonFail(400, "days must be 1 to 3650");
    return;
  }
  time_t now = chip_->wallTime();
  if (days && now < CAM_CLOCK_VALID_AFTER) {
    c.out = jsonFail(503, "the hub's clock is not set yet, so it cannot tell which days those are; try again");
    return;
  }
  if (downloadingHistory()) {  // one download at a time, as the log keeps one place it has got to
    c.out = jsonFail(503, "the history is being downloaded already; try again when that is done");
    return;
  }
  alarm_.log().save(false);
  alarm_.log().csvBegin(sensor, days ? now - (time_t)days * 86400 : 0);  // made as it is sent, so its size is not known in advance
  c.out =
      "HTTP/1.1 200 OK\r\nContent-Type: text/csv; charset=utf-8\r\nContent-Disposition: attachment; filename=\"hub-events.csv\"\r\n"
      "Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n";
  c.stream = &csvRead_;
}
