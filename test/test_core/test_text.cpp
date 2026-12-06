// Text for people: event names and notifications, durations, names cut to fit, and the JSON the pages read.
#include "tests.h"
#include "cam_json_read.h"
#include "cam_telegram.h"
#include "cam_fetch.h"
#include "cam_nvr_report.h"
#include "cam_number.h"
#include "cam_text.h"
#include "cam_checkin.h"
#include "cam_events.h"
#include "cam_telegram_bot.h"

// Telegram's updates: each message and button press, with its chat and time, and the offset past the newest.
static void telegram_updates_are_read() {
  std::vector<CamTelegramUpdate> u;
  long long next = 0;
  TEST_ASSERT_TRUE(camTelegramUpdates(
      "{\"ok\":true,\"result\":[{\"update_id\":7,\"message\":{\"message_id\":3,\"date\":1765000000,\"chat\":{\"id\":111,\"first_name\":\"Ana\"},"
      "\"text\":\"/status\"}},{\"update_id\":8,\"callback_query\":{\"id\":\"cb1\",\"data\":\"d60\",\"message\":{\"message_id\":4,\"date\":1765000010,"
      "\"chat\":{\"id\":111}}}},{\"update_id\":9,\"edited_message\":{\"chat\":{\"id\":5}}}]}",
      u, next));
  TEST_ASSERT_EQUAL(10, next);  // past the newest, the edit not acted on included
  TEST_ASSERT_EQUAL(2, u.size());
  TEST_ASSERT_EQUAL_STRING("111", u[0].chat.c_str());
  TEST_ASSERT_EQUAL_STRING("/status", u[0].text.c_str());
  TEST_ASSERT_EQUAL_STRING("Ana", u[0].chatName.c_str());
  TEST_ASSERT_FALSE(u[0].callback);
  TEST_ASSERT_TRUE(u[1].callback);
  TEST_ASSERT_EQUAL_STRING("cb1", u[1].callbackId.c_str());
  TEST_ASSERT_EQUAL_STRING("d60", u[1].text.c_str());
  TEST_ASSERT_EQUAL(4, u[1].messageId);
  TEST_ASSERT_EQUAL(1765000010, u[1].date);
  TEST_ASSERT_FALSE(camTelegramUpdates("{\"ok\":false}", u, next));
  // The bodies the replies go in.
  TEST_ASSERT_EQUAL_STRING("{\"offset\":-1,\"limit\":20,\"timeout\":0,\"allowed_updates\":[\"message\",\"callback_query\",\"my_chat_member\"]}\n",
                           camTelegramListenAsk(-1, 0).c_str());
  TEST_ASSERT_EQUAL_STRING(
      "{\"chat_id\":\"111\",\"text\":\"Go?\",\"reply_markup\":{\"inline_keyboard\":[[{\"text\":\"Yes\",\"callback_data\":\"y\"},"
      "{\"text\":\"No\",\"callback_data\":\"n\"}]]}}\n",
      camTelegramButtons("111", "Go?", {{{"Yes", "y"}, {"No", "n"}}}).c_str());
  TEST_ASSERT_EQUAL_STRING("{\"callback_query_id\":\"cb1\"}\n", camTelegramAnswer("cb1", "").c_str());
  TEST_ASSERT_EQUAL_STRING("{\"chat_id\":\"111\",\"message_id\":4,\"text\":\"Done\"}\n", camTelegramEdit("111", 4, "Done").c_str());
  TEST_ASSERT_EQUAL_STRING("{\"commands\":[{\"command\":\"away\",\"description\":\"Arm away\"}]}\n",
                           camTelegramCommandMenu({{"away", "Arm away"}}).c_str());
}

// A pretend hub for the bot: what it was asked to do, and what it sent.
struct BotRig {
  CamArmMode mode = CAM_ARMED_AWAY;
  uint32_t minutes = 99;
  int arms = 0, snaps = 0;
  CamBotSnap snapResult = CAM_SNAP_ASKED;
  std::vector<std::pair<char, std::string>> sent;
  CamTelegramBot bot;
  BotRig() : bot(hooks()) {}
  CamBotHooks hooks() {
    CamBotHooks h;
    h.status = [this] {
      CamBotStatus s;
      if (mutedGate) s.muted = {{"Gate", 3500}};
      s.hub = "hub.local";
      s.nvrSet = s.nvrListening = true;
      s.nodes = 2;
      s.heard = 1;
      s.problems = {"Gate: silent"};
      s.lastAlert = "Gate";
      s.lastAlertAgoS = 600;
      return s;
    };
    h.sensors = [] { return std::vector<CamBotSensor>{{"Gate", "firing"}, {"Hall", "quiet"}}; };
    h.cameras = [] { return std::vector<CamBotCamera>{{13, "D13-Pavilhao"}, {12, "D12-Neppeli"}, {1, "D1"}, {10, "D10-2Lentes"}}; };
    h.mode = [this] { return mode; };
    h.arm = [this](CamArmMode m, uint32_t min) {
      mode = m;
      minutes = min;
      arms++;
      return true;
    };
    h.snap = [this](int) {
      snaps++;
      return snapResult;
    };
    h.mute = [this](const std::string& s) {
      if (s != "02-00-00-00-00-01/1") return std::string();
      mutedGate = true;
      return std::string("Gate");
    };
    h.unmute = [this](const std::string& s) {
      if (s != "02-00-00-00-00-01/1" || !mutedGate) return std::string();
      mutedGate = false;
      return std::string("Gate");
    };
    h.wasYou = [this](const std::string& s) {
      wasYou++;
      return s == "02-00-00-00-00-01/1" ? std::string("Gate") : std::string();
    };
    h.muted = [this] {
      return mutedGate ? std::vector<std::pair<std::string, std::string>>{{"02-00-00-00-00-01/1", "Gate"}}
                       : std::vector<std::pair<std::string, std::string>>{};
    };
    h.send = [this](char kind, const std::string& body) { sent.push_back({kind, body}); };
    return h;
  }
  bool mutedGate = false;
  int wasYou = 0;
  bool said(const char* text) const { return !sent.empty() && sent.back().second.find(text) != std::string::npos; }
};

static CamTelegramUpdate msg(const std::string& text, const std::string& chat = "111", long long date = 1765000000) {
  CamTelegramUpdate u;
  u.chat = chat;
  u.text = text;
  u.date = date;
  return u;
}

static CamTelegramUpdate press(const std::string& data, long long date = 1765000000) {
  CamTelegramUpdate u = msg(data, "111", date);
  u.callback = true;
  u.callbackId = "cb";
  u.messageId = 4;
  return u;
}

// Each command does what it says, only for the saved chat; disarming only when allowed, and after its question.
static void telegram_commands_do_what_they_say() {
  const time_t now = 1765000030;
  BotRig r;
  r.bot.handle(msg("/away", "999"), "111", true, now);
  TEST_ASSERT_TRUE(r.sent.empty() && r.arms == 0);  // a stranger is told nothing
  r.bot.handle(msg("/away", "111", now - 200), "111", true, now);
  TEST_ASSERT_TRUE(r.sent.empty() && r.arms == 0);  // sent while the hub was off: not acted on now
  r.bot.handle(msg("/status"), "111", true, now);
  TEST_ASSERT_TRUE(r.said("Armed away") && r.said("The NVR is listening") && r.said("Nodes: 1 of 2") && r.said("Last alert: Gate, 10 min ago") &&
                   r.said("• Gate: silent"));
  r.mode = CAM_DISARMED;
  r.bot.handle(msg("/away@my_hub_bot"), "111", false, now);  // as a group writes it
  TEST_ASSERT_TRUE(r.mode == CAM_ARMED_AWAY && r.said("✅ Armed away."));
  r.bot.handle(msg("/home"), "111", false, now);  // from away it watches less: as a disarm
  TEST_ASSERT_TRUE(r.mode == CAM_ARMED_AWAY && r.said("needs disarming from Telegram turned on"));
  r.bot.handle(msg("/disarm"), "111", false, now);
  TEST_ASSERT_TRUE(r.mode == CAM_ARMED_AWAY && r.said("Disarming from Telegram is off"));
  r.bot.handle(press("d0"), "111", false, now);  // a button from before it was turned off
  TEST_ASSERT_TRUE(r.mode == CAM_ARMED_AWAY && r.said("Disarming from Telegram is off"));
  r.bot.handle(msg("/home"), "111", true, now);
  TEST_ASSERT_TRUE(r.mode == CAM_ARMED_HOME && r.said("✅ Armed home."));
  int armsBefore = r.arms;
  r.bot.handle(msg("/disarm"), "111", true, now);
  TEST_ASSERT_TRUE(r.arms == armsBefore && r.sent.back().first == 'm' && r.said("Disarm the hub?") && r.said("\"callback_data\":\"d60\""));
  r.bot.handle(press("dx"), "111", true, now);
  TEST_ASSERT_TRUE(r.mode == CAM_ARMED_HOME && r.sent.back().first == 'e' && r.said("Not disarmed."));
  r.bot.handle(press("d60", now - 400), "111", true, now);  // a question left too long
  TEST_ASSERT_TRUE(r.mode == CAM_ARMED_HOME && r.said("too old"));
  r.bot.handle(press("d60"), "111", true, now);
  TEST_ASSERT_TRUE(r.mode == CAM_DISARMED && r.minutes == 60 && r.said("Disarmed for 1 h."));
  TEST_ASSERT_EQUAL('a', r.sent[r.sent.size() - 2].first);  // the press answered, so the app stops waiting
  r.bot.handle(press("d0"), "111", true, now);
  TEST_ASSERT_TRUE(r.minutes == 0 && r.said("Disarmed until armed again."));
}

// The buttons under an alert: mute that sensor's messages, with Unmute after; it was you; disarm, asking first. Each
// changes the alert to say what was done, keeping its text.
static void telegram_alert_buttons_do_what_they_say() {
  const time_t now = 1765000030;
  BotRig r;
  int step = 0;
  auto ok = [&](bool c) {  // each check numbered, with the last message sent, should one fail
    step++;
    TEST_ASSERT_TRUE_MESSAGE(c, (std::to_string(step) + ": " + (r.sent.empty() ? std::string() : r.sent.back().second)).c_str());
  };
  CamTelegramUpdate m = press("m:02-00-00-00-00-01/1");
  m.messageText = "🚨 Alert: Gate";
  r.bot.handle(m, "111", false, now);
  ok(r.mutedGate && r.sent.back().first == 'e' && r.said("🚨 Alert: Gate\\n\\n🔕 Gate's messages muted for 1 h.") &&
     r.said("\"callback_data\":\"u:02-00-00-00-00-01/1\""));
  r.bot.handle(msg("/status"), "111", false, now);
  ok(r.said("🔕 Gate: messages muted"));
  CamTelegramUpdate u = press("u:02-00-00-00-00-01/1");
  u.messageText = "🚨 Alert: Gate\n\n🔕 Gate's messages muted for 1 h.";
  r.bot.handle(u, "111", false, now);
  ok(!r.mutedGate && r.said("🔔 Gate's messages are on again.") && !r.said("callback_data"));
  r.bot.handle(u, "111", false, now);  // again: it was not muted
  ok(r.sent[r.sent.size() - 2].second.find("were not muted") != std::string::npos);
  r.bot.handle(press("m:02-00-00-00-00-01/1", now - 90000), "111", false, now);  // a day-old alert
  ok(!r.mutedGate && r.said("too old for its buttons"));
  r.bot.handle(press("m:02-00-00-00-00-09/1"), "111", false, now);
  ok(r.said("That sensor is gone."));
  r.bot.handle(press("y:02-00-00-00-00-01/1"), "111", false, now);
  ok(r.wasYou == 1 && r.said("Noted in the history: it was you."));
  r.bot.handle(press("dq"), "111", false, now);  // not allowed: only the press answered, with why
  ok(r.sent.back().first == 'a' && r.said("Disarming from Telegram is off."));
  r.bot.handle(press("dq"), "111", true, now);
  ok(r.sent.back().first == 'm' && r.said("Disarm the hub?") && r.mode == CAM_ARMED_AWAY);
  r.bot.handle(press("m:02-00-00-00-00-01/1", now), "999", true, now);  // another chat's press
  ok(!r.mutedGate);
  // /unmute: none, one, and by name.
  r.bot.handle(msg("/unmute"), "111", false, now);
  ok(r.said("No sensor's messages are muted."));
  r.mutedGate = true;
  r.bot.handle(msg("/unmute gate"), "111", false, now);
  ok(!r.mutedGate && r.said("Gate's messages are on again."));
}

static void telegram_snap_and_sensors_answer() {
  const time_t now = 1765000030;
  BotRig r;
  r.bot.handle(msg("/snap"), "111", false, now);
  TEST_ASSERT_TRUE(r.snaps == 0 && r.said("Which camera?") && r.said("\"callback_data\":\"s13\"") && r.said("\"callback_data\":\"s10\""));
  r.bot.handle(msg("/snap d13"), "111", false, now);  // the start of its name will do
  TEST_ASSERT_TRUE(r.snaps == 1 && r.said("Asking D13-Pavilhao for a picture"));
  r.bot.handle(msg("/snap D1"), "111", false, now);  // a whole name is that one, though another starts with it
  TEST_ASSERT_TRUE(r.snaps == 2 && r.said("Asking D1 for a picture"));
  r.bot.handle(msg("/snap d"), "111", false, now);  // more than one: choose
  TEST_ASSERT_TRUE(r.snaps == 2 && r.said("Which camera?"));
  r.bot.handle(msg("/snap garden"), "111", false, now);
  TEST_ASSERT_TRUE(r.said("No camera is called garden"));
  r.snapResult = CAM_SNAP_TOO_SOON;
  r.bot.handle(press("s12"), "111", false, now);
  TEST_ASSERT_TRUE(r.snaps == 3 && r.sent.back().first == 'e' && r.said("sent a picture moments ago"));
  r.bot.handle(msg("/sensors"), "111", false, now);
  TEST_ASSERT_TRUE(r.said("• Gate: firing") && r.said("• Hall: quiet"));
  r.bot.handle(msg("/fly"), "111", false, now);
  TEST_ASSERT_TRUE(r.said("There is no command /fly"));
  r.bot.handle(msg("/help"), "111", false, now);
  TEST_ASSERT_TRUE(r.said("/snap") && r.said("Disarming from Telegram is off"));
  r.bot.handle(msg("hello"), "111", false, now);
  TEST_ASSERT_TRUE(r.said("Send /help"));
  camSetTextLanguage("pt");
  r.bot.handle(msg("/away"), "111", false, now);
  TEST_ASSERT_TRUE(r.said("Armada ausente."));
  camSetTextLanguage("en");
}

// The outside check's address: http or https with a host, nothing that could break the request it goes in.
static void the_outside_checks_address_is_checked_and_its_failure_address_made() {
  TEST_ASSERT_TRUE(camCheckUrlValid(""));  // none
  TEST_ASSERT_TRUE(camCheckUrlValid("https://hc-ping.com/0a1b2c3d-4e5f-6789-abcd-ef0123456789"));
  TEST_ASSERT_TRUE(camCheckUrlValid("http://192.168.8.5:3001/api/push/AbC123?status=up&msg=OK&ping="));
  for (const char* bad : {"hc-ping.com/x", "ftp://host/x", "https://", "https:///path", "https://host/a b", "https://host/\"x", "http://:80/x"})
    TEST_ASSERT_FALSE_MESSAGE(camCheckUrlValid(bad), bad);
  TEST_ASSERT_FALSE(camCheckUrlValid("https://h/" + std::string(200, 'a')));
  // healthchecks.io's: /fail after the path, the query kept.
  TEST_ASSERT_EQUAL_STRING("https://hc-ping.com/abc/fail", camCheckProblemUrl("https://hc-ping.com/abc").c_str());
  TEST_ASSERT_EQUAL_STRING("https://hc-ping.com/abc/fail", camCheckProblemUrl("https://hc-ping.com/abc/").c_str());
  TEST_ASSERT_EQUAL_STRING("https://hc-ping.com/abc/fail?rid=1", camCheckProblemUrl("https://hc-ping.com/abc?rid=1").c_str());
  // Uptime Kuma's push: its status says it.
  TEST_ASSERT_EQUAL_STRING("http://10.0.0.2:3001/api/push/K1?status=down&msg=OK",
                           camCheckProblemUrl("http://10.0.0.2:3001/api/push/K1?status=up&msg=OK").c_str());
  TEST_ASSERT_EQUAL_STRING("http://10.0.0.2:3001/api/push/K1?status=down", camCheckProblemUrl("http://10.0.0.2:3001/api/push/K1").c_str());
}

// The calls: the first at once, then every interval after the last try, and at once, but not too often, when the hub
// starts or stops protecting; each answer said as it went.
static void the_outside_check_calls_on_time() {
  CamCheckIn k;
  TEST_ASSERT_FALSE(k.due(0, false));  // no address
  k.set("https://hc-ping.com/abc", 5);
  TEST_ASSERT_TRUE(k.due(1000, false));
  TEST_ASSERT_EQUAL_STRING("https://hc-ping.com/abc", k.address(false).c_str());
  k.started(1000, false);
  TEST_ASSERT_FALSE(k.due(1500, false));  // under way
  k.finished(2000, 200, 1765000000);
  TEST_ASSERT_TRUE(k.lastOk());
  TEST_ASSERT_EQUAL_STRING("received", k.result().c_str());
  TEST_ASSERT_FALSE(k.due(1000 + 299999, false));
  TEST_ASSERT_TRUE(k.due(1000 + 300000, false));
  // Not protecting: told at once, but not within 30 seconds of the last call.
  TEST_ASSERT_FALSE(k.due(1000 + 29999, true));
  TEST_ASSERT_TRUE(k.due(1000 + 30000, true));
  k.started(40000, true);
  k.finished(41000, 0, 0);
  TEST_ASSERT_FALSE(k.lastOk());
  TEST_ASSERT_TRUE(k.lastProblem());
  TEST_ASSERT_EQUAL_STRING("could not reach the service", k.result().c_str());
  TEST_ASSERT_FALSE(k.due(50000, true));  // a failed call waits its interval too, with no pile-up
  k.started(340000, true);
  k.finished(341000, 404, 0);
  TEST_ASSERT_EQUAL_STRING("the service answered 404", k.result().c_str());
  k.sendNow();  // Send a check now
  TEST_ASSERT_TRUE(k.due(342000, true));
  k.started(342000, true);
  k.finished(342500, 200, 0);
  k.set("https://hc-ping.com/abc", 5);  // the same settings: nothing sooner
  TEST_ASSERT_FALSE(k.due(343000, true));
  k.set("https://hc-ping.com/abc", 10);  // a new interval: at once
  TEST_ASSERT_TRUE(k.due(343000, true));
  k.set("", 10);  // none: nothing, and nothing said
  TEST_ASSERT_FALSE(k.due(400000, true));
  TEST_ASSERT_EQUAL_STRING("", k.result().c_str());
  CamCheckIn longest;
  longest.set("https://x/y", 999);  // kept within 1 to 60 minutes
  longest.started(0, false);
  longest.finished(1, 200, 0);
  TEST_ASSERT_FALSE(longest.due(60 * 60000 - 1, false));
  TEST_ASSERT_TRUE(longest.due(60 * 60000, false));
}

// The daily check says when the outside check is not getting through, in the language chosen, and nothing when it is.
static void the_daily_check_says_when_the_outside_check_fails() {
  CamDailyCheck d;
  d.hub = "hub";
  TEST_ASSERT_TRUE(camDailyMessage(d).find("outside check") == std::string::npos);
  d.outsideFailing = "the service answered 404";
  TEST_ASSERT_TRUE(camDailyMessage(d).find("⚠️ The outside check is not getting through: the service answered 404.") != std::string::npos);
  camSetTextLanguage("pt");
  TEST_ASSERT_TRUE(camDailyMessage(d).find("A verificação externa não está a chegar: o serviço respondeu 404.") != std::string::npos);
  d.outsideFailing = "could not reach the service";
  TEST_ASSERT_TRUE(camDailyMessage(d).find("não foi possível chegar ao serviço") != std::string::npos);
  camSetTextLanguage("en");
}

// Numbers from outside are read whole and within range, never cut down to fit, so input 257 does not become input 1.
static void numbers_are_read_whole_and_within_range() {
  uint8_t input = 7;
  TEST_ASSERT_TRUE(camNumber(std::string("255"), input));
  TEST_ASSERT_EQUAL(255, input);
  for (const char* bad : {"256", "257", "", " 5", "5 ", "+5", "-1", "5a", "0x5", "1.5", "99999999999999999999"}) {
    input = 7;
    TEST_ASSERT_FALSE_MESSAGE(camNumber(std::string(bad), input), bad);
    TEST_ASSERT_EQUAL_MESSAGE(7, input, bad);  // left as it was
  }
  long long signedValue = 0;
  TEST_ASSERT_TRUE(camNumber(std::string("-12"), signedValue));
  TEST_ASSERT_EQUAL(-12, (int)signedValue);
  uint16_t port = 0;
  TEST_ASSERT_FALSE(camNumberIn(std::string("0"), (uint16_t)1, (uint16_t)65535, port));
  TEST_ASSERT_FALSE(camNumberIn(std::string("65536"), (uint16_t)1, (uint16_t)65535, port));
  TEST_ASSERT_TRUE(camNumberIn(std::string("8080"), (uint16_t)1, (uint16_t)65535, port));
  TEST_ASSERT_EQUAL(8080, port);
  long code = 0;
  TEST_ASSERT_TRUE(camNumber(std::string("4a"), code, 16));
  TEST_ASSERT_EQUAL(0x4a, (int)code);

  // Where outside text is read.
  HttpUrl url;
  TEST_ASSERT_TRUE(parseHttpUrl("http://host:8080/x", url));
  TEST_ASSERT_EQUAL(8080, url.port);
  TEST_ASSERT_FALSE(parseHttpUrl("http://host:8080x/", url));
  TEST_ASSERT_FALSE(parseHttpUrl("http://host:70000/", url));
  TEST_ASSERT_EQUAL_STRING("A&B&#65x;", xmlFirstText("<a>&#65;&amp;&#x42;&#65x;</a>", "a").c_str());
  CamNodeInfo info;
  TEST_ASSERT_TRUE(camParseNodeInfo("every=60\nrestarts=3", info));
  TEST_ASSERT_EQUAL(60, info.everyS);
  TEST_ASSERT_FALSE(camParseNodeInfo("every=60s", info));
  TEST_ASSERT_FALSE(camParseNodeInfo("restarts=65536", info));
  TEST_ASSERT_EQUAL(CAM_PATH_SENSOR, camClassifyPath("AA-BB-CC-DD-EE-01/255"));
  TEST_ASSERT_TRUE(camClassifyPath("AA-BB-CC-DD-EE-01/256") != CAM_PATH_SENSOR);
  TEST_ASSERT_TRUE(camClassifyPath("AA-BB-CC-DD-EE-01/01") != CAM_PATH_SENSOR);
}

// Every event kind has a name of its own, so none is shown or sent as a plain "alert", and every name is in the list
// Home Assistant is told to expect.
static void every_event_kind_has_its_own_name() {
  std::vector<const char*> names = camEventNames();
  for (int kind = 1; kind < CAM_EVENT_KIND_COUNT; kind++) {
    const char* name = camEventName((uint8_t)kind, true, false);
    TEST_ASSERT_TRUE_MESSAGE(strcmp(name, "alert") != 0, ("kind " + std::to_string(kind) + " has no name in camEventName").c_str());
    for (int variant = 0; variant < 4; variant++) {
      const char* each = camEventName((uint8_t)kind, (variant & 1) == 0, (variant & 2) != 0);
      bool listed = false;
      for (const char* n : names) listed = listed || strcmp(n, each) == 0;
      TEST_ASSERT_TRUE_MESSAGE(listed, each);
    }
  }
  for (size_t i = 0; i < names.size(); i++)
    for (size_t k = i + 1; k < names.size(); k++) TEST_ASSERT_TRUE(strcmp(names[i], names[k]) != 0);
}

static void the_daily_check_says_what_matters() {
  CamDailyCheck d;
  d.hub = "esp-alarmhub";
  d.mode = "away";
  d.nodes = 3;
  d.heard = 3;
  d.nvrListening = true;
  TEST_ASSERT_EQUAL_STRING(
      "📋 Daily check, esp-alarmhub\n"
      "Nodes: 3 of 3 heard in the last day\n"
      "Alerts: 0 in the last day\n"
      "Armed away · the NVR is listening\n"
      "No test alert in the last month: send one from the hub's Overview, to see that the NVR still records.\n"
      "\n"
      "No problems with the sensors.",
      camDailyMessage(d).c_str());
  d.heard = 2;
  d.problems = {"Gate: silent", "Shed: low battery"};
  d.alerts = 1;
  d.notDelivered = 1;
  d.allCounted = false;
  d.nvrListening = false;
  d.mode = "disarmed";
  d.testAgoS = 3 * 86400;
  d.nvr = "📹 NVR: no problems";
  TEST_ASSERT_EQUAL_STRING(
      "📋 Daily check, esp-alarmhub\n"
      "Nodes: 2 of 3 heard in the last day\n"
      "Alerts: at least 1 in the last day, 1 not delivered to the NVR\n"
      "Disarmed · the NVR is NOT listening\n"
      "Last test alert 3 days 0 h ago.\n"
      "\n"
      "Problems:\n"
      "• Gate: silent\n"
      "• Shed: low battery\n"
      "\n"
      "📹 NVR: no problems",
      camDailyMessage(d).c_str());
  d.nvr.clear();
  // Cameras a photo could not be taken from, after every try, in a part of their own.
  d.photosFailed = {"D11, 2 times: could not reach the camera"};
  TEST_ASSERT_TRUE(camDailyMessage(d).find("\n\n📷 Photos that could not be taken:\n• D11, 2 times: could not reach the camera") !=
                   std::string::npos);
  d.photosFailed.clear();
  d.notDelivered = 0;
  d.alerts = 4;
  TEST_ASSERT_TRUE(camDailyMessage(d).find("Alerts: at least 4 in the last day, all delivered to the NVR") != std::string::npos);
  // The main loop's stack, told only when it came close to running out.
  d.stackLeast = 2400;
  TEST_ASSERT_TRUE(camDailyMessage(d).find("stack") == std::string::npos);
  d.stackLeast = 700;
  TEST_ASSERT_TRUE(camDailyMessage(d).find("⚠️ The main loop's stack came within 700 bytes of running out") != std::string::npos);
  d.stackLeast = 0;  // not known
  // On the backup network, the NVR may not be there: said every day while it lasts.
  d.backupNetwork = "Fabrica";
  TEST_ASSERT_TRUE(camDailyMessage(d).find("On its backup Wi-Fi network, Fabrica, as its main one is not answering") != std::string::npos);
  d.backupNetwork.clear();
  TEST_ASSERT_TRUE(camDailyMessage(d).find("backup") == std::string::npos);
  // Over a month since the last test alert, the daily check asks for one, so the reminder reaches the phone.
  d.testAgoS = 31LL * 86400;
  TEST_ASSERT_TRUE(camDailyMessage(d).find("Last test alert 31 days 0 h ago, over a month: send one from the hub's Overview") != std::string::npos);
  d.testAgoS = 29LL * 86400;
  TEST_ASSERT_TRUE(camDailyMessage(d).find("over a month") == std::string::npos);
}

// Under Notifications the messages can be in Portuguese: whole sentences, each in its own word order, with the names,
// numbers and times in them, and the events' names too.
// A version as people read it: the release and the build after it, never the commit; anything else as it is.
static void a_version_is_its_release_and_build() {
  TEST_ASSERT_EQUAL_STRING("v0.10.2 build 69", camVersionShort("v0.10.2-69-ge70dd2a").c_str());
  TEST_ASSERT_EQUAL_STRING("v0.10.2 build 69", camVersionShort("v0.10.2-69-ge70dd2a-modified").c_str());
  TEST_ASSERT_EQUAL_STRING("v1.0.0-rc1 build 3", camVersionShort("v1.0.0-rc1-3-g0123abc").c_str());
  for (const char* same : {"v0.10.3", "c336d03", "c336d03-modified", "unknown", "", "v1-x-gzz", "-3-gabc", "v1--gabc"})
    TEST_ASSERT_EQUAL_STRING_MESSAGE(same, camVersionShort(same).c_str(), same);
  camSetTextLanguage("pt");
  TEST_ASSERT_EQUAL_STRING("v0.10.2 compilação 69", camVersionSaid("v0.10.2-69-ge70dd2a").c_str());
  TEST_ASSERT_EQUAL_STRING("v0.10.2 compilação 69", camVersionSaid("v0.10.2 build 69").c_str());  // as the history keeps it
  TEST_ASSERT_EQUAL_STRING("v0.10.3", camVersionSaid("v0.10.3").c_str());
  camSetTextLanguage("en");
  TEST_ASSERT_EQUAL_STRING("v0.10.2 build 69", camVersionSaid("v0.10.2 build 69").c_str());
}

static void messages_can_be_in_portuguese() {
  camSetTextLanguage("pt");
  CamDailyCheck d;
  d.hub = "central";
  d.mode = "home";
  d.nodes = 3;
  d.heard = 2;
  d.problems = {std::string("Portão: ") + camText("silent")};
  d.alerts = 1;
  d.nvrListening = true;
  d.testAgoS = 3 * 86400;
  TEST_ASSERT_EQUAL_STRING(
      "📋 Verificação diária, central\n"
      "Nós: 2 de 3 ouvidos no último dia\n"
      "Alertas: 1 no último dia, todos entregues ao NVR\n"
      "Armada em casa · o NVR está a ouvir\n"
      "Último alerta de teste há 3 dias 0 h.\n"
      "\n"
      "Problemas:\n"
      "• Portão: em silêncio",
      camDailyMessage(d).c_str());
  TEST_ASSERT_EQUAL_STRING("🚨 Alerta: Portão", camEventMessage(CAM_EVENT_REPORT, "Portão", "", S2O_AGE_UNKNOWN, false).c_str());
  TEST_ASSERT_EQUAL_STRING("🔓 Desarmada\nOs alertas ficam registados mas não são enviados ao NVR.\nFeito a partir de a página web, durante 1 h.",
                           camEventMessage(CAM_EVENT_DISARMED, "central", "the web page, for 1 h", S2O_AGE_UNKNOWN, false).c_str());
  TEST_ASSERT_EQUAL_STRING("🔄 O hub arrancou\nPorquê: ligação à corrente ou botão de reinício.\nDesligada até 2 h 0 min.",
                           camEventMessage(CAM_EVENT_HUB_STARTED, "central", "Power on or reset button", 7200, false).c_str());
  TEST_ASSERT_EQUAL_STRING(
      "🚨 Possível interferência\n3 nós deixaram de comunicar ao mesmo tempo. As baterias falham uma de cada vez, por isso algo pode estar a "
      "bloquear o rádio, como um inibidor.",
      camEventMessage(CAM_EVENT_JAMMING, "central", "3 nodes", S2O_AGE_UNKNOWN, false).c_str());
  TEST_ASSERT_EQUAL_STRING(
      "⚠️ Mudança de relógio recusada\nUma leitura de NTP teria atrasado o relógio 3 h 0 min. Alguém pode estar a falsificar a hora; se o "
      "relógio estiver errado, guarde a página Hora para aceitar a próxima leitura.",
      camEventMessage(CAM_EVENT_TIME_REFUSED, "central", "-10800 s", S2O_AGE_UNKNOWN, false).c_str());
  TEST_ASSERT_EQUAL_STRING("5 dias 2 h", camDurationText(5 * 86400 + 2 * 3600).c_str());
  camSetTextLanguage("en");
  TEST_ASSERT_EQUAL_STRING("🚨 Alert: Gate", camEventMessage(CAM_EVENT_REPORT, "Gate", "", S2O_AGE_UNKNOWN, false).c_str());
}

// Each language the build put in, from i18n/*.po: every event's name is in it, so no message is half English, and a
// language the hub does not have is English. tools/check_translations.py checks the phrases' {n} and plural forms.
static void each_language_has_every_event_name() {
  TEST_ASSERT_TRUE(CAM_LANGUAGE_COUNT >= 1);
  TEST_ASSERT_TRUE(camTextLanguageKnown("en") && camTextLanguageKnown("pt") && !camTextLanguageKnown("xx"));
  std::string missing;
  for (size_t i = 0; i < CAM_LANGUAGE_COUNT; i++) {
    camSetTextLanguage(CAM_LANGUAGES[i].code);
    for (const char* name : camEventNames())
      if (strcmp(camText(name), name) == 0) missing += std::string(CAM_LANGUAGES[i].code) + ": " + name + "; ";
  }
  camSetTextLanguage("xx");
  bool english = true;
  for (const char* name : camEventNames()) english = english && strcmp(camText(name), name) == 0;
  camSetTextLanguage("en");  // before the checks, so a failure leaves the other tests in English
  TEST_ASSERT_EQUAL_STRING("", missing.c_str());
  TEST_ASSERT_TRUE(english);
}

static void the_weekly_summary_says_what_matters() {
  CamWeeklySummary w;
  w.hub = "esp-alarmhub";
  w.mode = "away";
  w.nvrListening = true;
  TEST_ASSERT_EQUAL_STRING(
      "📊 Weekly summary, esp-alarmhub\n"
      "Alerts: 0 in the last 7 days\n"
      "0 problems reported\n"
      "Armed away · the NVR is listening\n"
      "No test alert this week.\n"
      "\n"
      "No problems with the sensors now.",
      camWeeklyMessage(w).c_str());
  w.alerts = 12;
  w.busiest = "Gate";
  w.busiestAlerts = 7;
  w.held = 2;
  w.problems = 1;
  w.batteries = {"Shed: about 12 days"};
  w.nowProblems = {"Shed: low battery"};
  w.testAgoS = 2 * 86400;
  TEST_ASSERT_EQUAL_STRING(
      "📊 Weekly summary, esp-alarmhub\n"
      "Alerts: 12 in the last 7 days, all delivered to the NVR\n"
      "Most from Gate (7)\n"
      "2 more only logged, while disarmed, armed home or in quiet hours\n"
      "1 problem reported\n"
      "Armed away · the NVR is listening\n"
      "Last test alert 2 days 0 h ago.\n"
      "\n"
      "Batteries running low:\n"
      "• Shed: about 12 days\n"
      "\n"
      "Problems now:\n"
      "• Shed: low battery",
      camWeeklyMessage(w).c_str());
  w.notDelivered = 3;
  w.allCounted = false;
  TEST_ASSERT_TRUE(camWeeklyMessage(w).find("Alerts: at least 12 in the last 7 days, 3 not delivered to the NVR") != std::string::npos);
}

static void long_names_are_cut_between_characters() {
  char out[6];
  camCopyText(out, sizeof(out), "abc");
  TEST_ASSERT_EQUAL_STRING("abc", out);
  camCopyText(out, sizeof(out), "abcde");
  TEST_ASSERT_EQUAL_STRING("abcde", out);
  camCopyText(out, sizeof(out), "abcdef");
  TEST_ASSERT_EQUAL_STRING("abcde", out);
  camCopyText(out, sizeof(out), "abcd\xC3\xA3");  // "abcdã" needs 6 bytes, so the whole letter goes
  TEST_ASSERT_EQUAL_STRING("abcd", out);
  camCopyText(out, sizeof(out), "abc\xC3\xA3x");  // "abcãx": the letter fits, the x does not
  TEST_ASSERT_EQUAL_STRING("abc\xC3\xA3", out);
  camCopyText(out, sizeof(out), "ab\xE2\x82\xAC\xE2\x82\xAC");  // "ab€€": one 3-byte euro sign fits
  TEST_ASSERT_EQUAL_STRING("ab\xE2\x82\xAC", out);
}

static void durations_read_as_people_say_them() {
  TEST_ASSERT_EQUAL_STRING("1 min", camDurationText(1).c_str());
  TEST_ASSERT_EQUAL_STRING("59 min", camDurationText(59 * 60).c_str());
  TEST_ASSERT_EQUAL_STRING("2 h 13 min", camDurationText(2 * 3600 + 13 * 60).c_str());
  TEST_ASSERT_EQUAL_STRING("3 days 4 h", camDurationText(3 * 86400 + 4 * 3600).c_str());
}

static void each_notification_has_one_wording() {
  TEST_ASSERT_EQUAL_STRING("🚨 Alert: Gate", camEventMessage(CAM_EVENT_REPORT, "Gate", "", S2O_AGE_UNKNOWN, false).c_str());
  TEST_ASSERT_EQUAL_STRING("⚠️ Delayed alert not delivered: Gate\nThe NVR was not listening, so it did not record it.",
                           camEventMessage(CAM_EVENT_NOT_DELIVERED, "Gate", "", S2O_AGE_UNKNOWN, true).c_str());
  TEST_ASSERT_EQUAL_STRING("🔄 The hub started\nWhy: Power on.\nOff for up to 2 h 0 min.",
                           camEventMessage(CAM_EVENT_HUB_STARTED, "hub.local", "Power on", 7200, false).c_str());
  TEST_ASSERT_EQUAL_STRING("🔇 Gate went silent\nNot heard for a while. Check its battery, or whether it was moved.",
                           camEventMessage(CAM_EVENT_SILENT, "Gate", "", S2O_AGE_UNKNOWN, false).c_str());
  TEST_ASSERT_EQUAL_STRING("🔒 Armed away", camEventMessage(CAM_EVENT_ARMED, "hub.local", "", S2O_AGE_UNKNOWN, false).c_str());
}

static void json_writer_places_commas_and_brackets() {
  std::string out;
  CamJson j(out);
  j.object().num("a", 1).array("b").num(2).str("x").null().flag(true).end().object("c").end().array("d").end().num("e", false, 5).num("f", true, -7);
  j.str("g", false, "no").str("h", true, "yes").finish();
  TEST_ASSERT_EQUAL_STRING("{\"a\":1,\"b\":[2,\"x\",null,true],\"c\":{},\"d\":[],\"e\":null,\"f\":-7,\"g\":null,\"h\":\"yes\"}\n", out.c_str());
  out.clear();
  CamJson(out).array().object().str("k", "v").finish();  // closes what is left open
  TEST_ASSERT_EQUAL_STRING("[{\"k\":\"v\"}]\n", out.c_str());
}

static void json_writer_escapes_any_text() {
  std::string out;
  CamJson(out).object().str("say \"hi\"", "a\"b\\c\nd\re\tf\x01g\x1f h\xc3\xa9").finish();
  TEST_ASSERT_EQUAL_STRING("{\"say \\\"hi\\\"\":\"a\\\"b\\\\c\\nd\\re\\tf\\u0001g\\u001f h\xc3\xa9\"}\n", out.c_str());
  TEST_ASSERT_EQUAL_STRING("{\"ok\":false,\"error\":\"can't \\\"x\\\"\"}\n", camJsonError("can't \"x\"").c_str());
}

// ---- reading JSON, as Telegram answers ----

static void json_reader_reads_what_telegram_sends() {
  CamJsonValue v;
  TEST_ASSERT_TRUE(
      camJsonParse(" {\"ok\":true,\"n\":-42,\"f\":1.5e3,\"s\":\"a\\\"b\\\\c\\n\\u00e9\\ud83d\\ude00\",\"l\":[1,null,false],\"o\":{}} ", v));
  TEST_ASSERT_TRUE(v.get("ok").flag);
  TEST_ASSERT_EQUAL(-42, (int)v.get("n").number);
  TEST_ASSERT_EQUAL(1, (int)v.get("f").number);                                            // the fraction dropped
  TEST_ASSERT_EQUAL_STRING("a\"b\\c\n\xC3\xA9\xF0\x9F\x98\x80", v.get("s").text.c_str());  // é and an emoji, as UTF-8
  TEST_ASSERT_EQUAL(3, (int)v.get("l").items.size());
  TEST_ASSERT_TRUE(v.get("l").items[1].type == CamJsonValue::NONE && v.get("l").items[2].type == CamJsonValue::BOOL);
  TEST_ASSERT_TRUE(v.get("o").type == CamJsonValue::OBJECT && v.get("missing").type == CamJsonValue::NONE);
  TEST_ASSERT_TRUE(v.get("n").get("x").type == CamJsonValue::NONE);  // a member of what is not an object
  TEST_ASSERT_TRUE(camJsonParse("9223372036854775807", v) && v.number == 9223372036854775807LL);
}

static void json_reader_refuses_what_is_not_json() {
  CamJsonValue v;
  const char* bad[] = {"",    "{",          "{\"a\":}",    "[1,]",        "{\"a\" 1}", "\"\\x\"", "\"a", "tru",      "01x",
                       "1 2", "{\"a\":1}x", "\"\\ud83d\"", "\"\\ude00\"", "-",         "1.",      "1e",  "\"\x01\"", "92233720368547758070"};
  for (const char* b : bad) TEST_ASSERT_FALSE_MESSAGE(camJsonParse(b, v), b);
  std::string deep(CAM_JSON_DEPTH + 2, '[');
  deep += std::string(CAM_JSON_DEPTH + 2, ']');
  TEST_ASSERT_FALSE(camJsonParse(deep, v));  // nesting that could use up the stack
  std::string fine(CAM_JSON_DEPTH, '[');
  fine += std::string(CAM_JSON_DEPTH, ']');
  TEST_ASSERT_TRUE(camJsonParse(fine, v));
}

// ---- Telegram ----

static void telegram_tokens_and_chats_are_checked() {
  TEST_ASSERT_TRUE(camTelegramTokenValid("123456789:AAHdqTcvCH1vGWJxfSeofSAs0K5PALDsaw"));
  TEST_ASSERT_FALSE(camTelegramTokenValid("123456789AAHdqTcvCH1vGWJxfSeofSAs0K5PALDsaw"));  // no colon
  TEST_ASSERT_FALSE(camTelegramTokenValid(":AAHdqTcvCH1vGWJxfSeofSAs0K5PALDsaw"));
  TEST_ASSERT_FALSE(camTelegramTokenValid("12a:AAHdqTcvCH1vGWJxfSeofSAs0K5PALDsaw"));
  TEST_ASSERT_FALSE(camTelegramTokenValid("123456789:short"));
  TEST_ASSERT_FALSE(camTelegramTokenValid("123456789:AAHdqTcvCH1vGWJxfSeofSAs0K5PAL/saw"));  // would change the path
  TEST_ASSERT_TRUE(camTelegramChatValid("123456789") && camTelegramChatValid("-1001234567890"));
  TEST_ASSERT_FALSE(camTelegramChatValid("") || camTelegramChatValid("-") || camTelegramChatValid("12a") || camTelegramChatValid("@channel"));
  TEST_ASSERT_EQUAL_STRING("/bot1:abc/sendMessage", camTelegramPath("1:abc", "sendMessage").c_str());
}

static void telegram_messages_are_sendmessage_bodies() {
  CamJsonValue v;
  TEST_ASSERT_TRUE(camJsonParse(camTelegramMessage("-100", "hub.local: alert: Gate\nGate (AA-BB-CC-DD-EE-01/1): alert", false), v));
  TEST_ASSERT_EQUAL_STRING("-100", v.get("chat_id").text.c_str());
  TEST_ASSERT_EQUAL_STRING("hub.local: alert: Gate\nGate (AA-BB-CC-DD-EE-01/1): alert", v.get("text").text.c_str());
  TEST_ASSERT_TRUE(v.get("disable_notification").type == CamJsonValue::BOOL && !v.get("disable_notification").flag);
  TEST_ASSERT_TRUE(camJsonParse(camTelegramMessage("1", "daily check", true), v) && v.get("disable_notification").flag);
  // A long one is cut to what Telegram takes, between characters.
  std::string longText(3999, 'x');
  longText += "\xC3\xA9\xC3\xA9";
  TEST_ASSERT_TRUE(camJsonParse(camTelegramMessage("1", longText, false), v));
  TEST_ASSERT_EQUAL(3999, (int)v.get("text").text.size());
  TEST_ASSERT_TRUE(camJsonParse(camTelegramUpdatesAsk(), v) && v.get("limit").number == 20);
}

static void telegram_photos_are_sendphoto_bodies() {
  const std::string jpeg("\xFF\xD8\xFF\xE0pic\xFF\xD9", 9);
  std::string b = camTelegramPhoto("111", "hub.local: alert: Gate, D12", jpeg, "BOUNDARY");
  TEST_ASSERT_EQUAL_STRING("multipart/form-data; boundary=BOUNDARY", camTelegramPhotoType("BOUNDARY").c_str());
  TEST_ASSERT_TRUE(b.compare(0, 12, "--BOUNDARY\r\n") == 0);
  TEST_ASSERT_TRUE(b.find("name=\"chat_id\"\r\n\r\n111\r\n") != std::string::npos);
  TEST_ASSERT_TRUE(b.find("name=\"caption\"\r\n\r\nhub.local: alert: Gate, D12\r\n") != std::string::npos);
  size_t at = b.find("Content-Type: image/jpeg\r\n\r\n");
  TEST_ASSERT_TRUE(at != std::string::npos && b.compare(at + 28, jpeg.size(), jpeg) == 0);  // the picture as it came
  TEST_ASSERT_TRUE(b.size() > 16 && b.compare(b.size() - 16, 16, "\r\n--BOUNDARY--\r\n") == 0);
  std::string longCaption(1100, 'x');
  b = camTelegramPhoto("1", longCaption, jpeg, "B");
  TEST_ASSERT_TRUE(b.find(std::string(1000, 'x') + "\r\n") != std::string::npos && b.find(std::string(1001, 'x')) == std::string::npos);
}

static void telegram_answers_say_what_to_do() {
  CamTelegramReply r = camTelegramReply(200, "{\"ok\":true,\"result\":{\"message_id\":5}}");
  TEST_ASSERT_TRUE(r.outcome == CamTelegramReply::SENT);
  TEST_ASSERT_EQUAL_STRING("sent", r.result.c_str());
  r = camTelegramReply(0, "");
  TEST_ASSERT_TRUE(r.outcome == CamTelegramReply::RETRY);  // no connection: sent again
  TEST_ASSERT_EQUAL_STRING("could not reach Telegram", r.result.c_str());
  r = camTelegramReply(429,
                       "{\"ok\":false,\"error_code\":429,\"description\":\"Too Many Requests: retry after 7\",\"parameters\":{\"retry_after\":7}}");
  TEST_ASSERT_TRUE(r.outcome == CamTelegramReply::RETRY && r.retryAfterS == 7);
  TEST_ASSERT_TRUE(camTelegramReply(502, "<html>Bad Gateway</html>").outcome == CamTelegramReply::RETRY);
  TEST_ASSERT_TRUE(camTelegramReply(200, "not json").outcome == CamTelegramReply::RETRY);
  r = camTelegramReply(401, "{\"ok\":false,\"error_code\":401,\"description\":\"Unauthorized\"}");
  TEST_ASSERT_TRUE(r.outcome == CamTelegramReply::REFUSED);
  TEST_ASSERT_EQUAL_STRING("Telegram refused the bot's token", r.result.c_str());
  r = camTelegramReply(400, "{\"ok\":false,\"error_code\":400,\"description\":\"Bad Request: chat not found\"}");
  TEST_ASSERT_TRUE(r.outcome == CamTelegramReply::REFUSED);
  TEST_ASSERT_TRUE(r.result.find("does not know that chat") != std::string::npos);
  r = camTelegramReply(403, "{\"ok\":false,\"error_code\":403,\"description\":\"Forbidden: bot was blocked by the user\"}");
  TEST_ASSERT_TRUE(r.outcome == CamTelegramReply::REFUSED && r.result.find("may not write") != std::string::npos);
}

static void telegram_chats_are_found_from_the_bots_messages() {
  std::vector<CamTelegramChat> chats;
  const char* updates =
      "{\"ok\":true,\"result\":["
      "{\"update_id\":1,\"message\":{\"chat\":{\"id\":111,\"type\":\"private\",\"first_name\":\"Ana\",\"last_name\":\"Silva\",\"username\":\"ana\"},"
      "\"text\":\"hi\"}},"
      "{\"update_id\":2,\"my_chat_member\":{\"chat\":{\"id\":-1002,\"type\":\"supergroup\",\"title\":\"Casa\"}}},"
      "{\"update_id\":3,\"message\":{\"chat\":{\"id\":111,\"type\":\"private\",\"first_name\":\"Ana\"},\"text\":\"again\"}},"
      "{\"update_id\":4,\"callback_query\":{}}]}";
  TEST_ASSERT_TRUE(camTelegramChats(updates, chats));
  TEST_ASSERT_EQUAL(2, (int)chats.size());  // each once, the newest first
  TEST_ASSERT_EQUAL_STRING("111", chats[0].id.c_str());
  TEST_ASSERT_EQUAL_STRING("Ana", chats[0].name.c_str());
  TEST_ASSERT_EQUAL_STRING("-1002", chats[1].id.c_str());
  TEST_ASSERT_EQUAL_STRING("Casa", chats[1].name.c_str());
  TEST_ASSERT_TRUE(camTelegramChats("{\"ok\":true,\"result\":[{\"update_id\":1,\"message\":{\"chat\":{\"id\":5,\"username\":\"bob\"}}}]}", chats));
  TEST_ASSERT_EQUAL_STRING("@bob", chats[0].name.c_str());
  TEST_ASSERT_TRUE(camTelegramChats("{\"ok\":true,\"result\":[]}", chats) && chats.empty());
  TEST_ASSERT_FALSE(camTelegramChats("{\"ok\":false,\"error_code\":401}", chats));
}

// ---- the cameras and the NVR ----

// NetIP's login hash, against the Python client that logged in to the real NVR (reference/dvrip.py).
static void netip_messages_are_built_and_read_and_only_reading_ones_sent() {
  TEST_ASSERT_EQUAL_STRING("tlJwpbo6", camNetIpHash("").c_str());
  TEST_ASSERT_EQUAL_STRING("LkM7s2Ht", camNetIpHash("abc").c_str());
  const std::string ask = "{\"Name\":\"ChannelTitle\"}";
  std::string m = camNetIpMessage(0x31, 2, CAM_NETIP_CONFIG_GET, ask);
  TEST_ASSERT_EQUAL(20 + (int)ask.size() + 2, (int)m.size());  // the header, the JSON, and "\n\0"
  TEST_ASSERT_EQUAL(0xFF, (uint8_t)m[0]);
  TEST_ASSERT_EQUAL(0x31, (uint8_t)m[4]);
  TEST_ASSERT_EQUAL(2, (uint8_t)m[8]);
  TEST_ASSERT_EQUAL(1042, (uint8_t)m[14] | (uint8_t)m[15] << 8);
  uint16_t id = 0;
  std::string json;
  TEST_ASSERT_EQUAL((int)m.size(), (int)camNetIpComplete(m + "more"));
  TEST_ASSERT_TRUE(camNetIpRead(m, id, json) && id == 1042 && json == "{\"Name\":\"ChannelTitle\"}");
  TEST_ASSERT_EQUAL(0, (int)camNetIpComplete(m.substr(0, m.size() - 1)));  // not whole yet
  TEST_ASSERT_TRUE(camNetIpMessage(1, 1, 1506, "{}").empty());             // restarts the NVR: never built
  TEST_ASSERT_TRUE(camNetIpMessage(1, 1, 1040, "{}").empty());             // writes its settings: never built
  TEST_ASSERT_TRUE(camNetIpMessage(1, 1, 1046, "{}").empty());             // writes the channel titles: never built
  TEST_ASSERT_FALSE(camNetIpMessage(0, 0, CAM_NETIP_LOGIN, "{}").empty());
  TEST_ASSERT_FALSE(camNetIpMessage(1, 1, CAM_NETIP_TITLES_GET, "{}").empty());
  TEST_ASSERT_TRUE(camNetIpMessage(1, 1, 1450, "{}").empty());  // sets its clock: never built
  for (uint16_t read : {CAM_NETIP_FILES_GET, CAM_NETIP_LOG_GET, CAM_NETIP_TIME_GET}) TEST_ASSERT_FALSE(camNetIpMessage(1, 1, read, "{}").empty());
}

// An answer's header ends at its first empty line, however its lines end: the GoAhead cameras end it with "\n\n".
static void an_answers_header_ends_at_its_first_empty_line() {
  size_t head = 0, body = 0;
  std::string crlf = "HTTP/1.1 200 OK\r\nA: b\r\n\r\n\xff\xd8\n\n";
  TEST_ASSERT_TRUE(camHttpHeadEnd(crlf, head, body));
  TEST_ASSERT_EQUAL_STRING("HTTP/1.1 200 OK\r\nA: b", crlf.substr(0, head).c_str());
  TEST_ASSERT_EQUAL_STRING("\xff\xd8\n\n", crlf.substr(body).c_str());
  std::string bare = "HTTP/1.1 200 OK\r\nContent-Type:image/jpeg\r\nConnection: close\n\n\xff\xd8\xff";
  TEST_ASSERT_TRUE(camHttpHeadEnd(bare, head, body));
  TEST_ASSERT_EQUAL_STRING("HTTP/1.1 200 OK\r\nContent-Type:image/jpeg\r\nConnection: close", bare.substr(0, head).c_str());
  TEST_ASSERT_EQUAL_STRING("\xff\xd8\xff", bare.substr(body).c_str());
  TEST_ASSERT_FALSE(camHttpHeadEnd("HTTP/1.1 200 OK\r\nA: b\r\n", head, body));  // not whole yet
}

// The NVR's clock, recordings and log, as the real NVR answered them (measured 2026-12-04).
static void the_nvrs_clock_recordings_and_log_are_read() {
  time_t t = 0;
  TEST_ASSERT_TRUE(camNvrTimeRead("2026-12-04 19:13:09", t));
  TEST_ASSERT_EQUAL_STRING("2026-12-04T19:13:09Z", iso(t).c_str());
  TEST_ASSERT_EQUAL_STRING("2026-12-04 19:13:09", camNvrTimeText(t).c_str());
  TEST_ASSERT_TRUE(camNvrTimeRead("2024-02-29 00:00:00", t) && camNvrTimeText(t) == "2024-02-29 00:00:00");
  for (const char* bad : {"", "2026-12-04T19:13:09", "2026-13-04 19:13:09", "2026-12-04 24:00:00", "2026-12-04 19:13:0x", "2026-12-04 19:13:09 "})
    TEST_ASSERT_FALSE(camNvrTimeRead(bad, t));
  std::vector<CamNvrRecording> recs;
  TEST_ASSERT_TRUE(
      camNvrRecordings("{\"Name\":\"OPFileQuery\",\"OPFileQuery\":["
                       "{\"BeginTime\":\"2026-12-04 18:46:44\",\"DiskNo\":0,\"EndTime\":\"2026-12-04 18:47:03\",\"FileLength\":\"0x0000006F\","
                       "\"FileName\":\"/idea0/2026-12-04/016/18.46.44-18.47.03[M][@2020e][0].h264\",\"SerialNo\":0},"
                       "{\"BeginTime\":\"2026-12-04 18:47:03\",\"EndTime\":\"2026-12-04 18:47:21\",\"FileName\":\"/idea0/x[R][@1][0].h264\"},"
                       "{\"BeginTime\":\"bad\",\"EndTime\":\"2026-12-04 18:47:21\",\"FileName\":\"x\"}],"
                       "\"Ret\":100,\"SessionID\":\"0x205\"}",
                       recs));
  TEST_ASSERT_EQUAL(2, (int)recs.size());  // the one with a time it cannot read is left out
  TEST_ASSERT_TRUE(recs[0].motion && !recs[1].motion);
  TEST_ASSERT_EQUAL(19, (int)(recs[0].end - recs[0].begin));
  TEST_ASSERT_TRUE(camNvrRecordings("{\"Name\":\"OPFileQuery\",\"Ret\":119,\"SessionID\":\"0x205\"}", recs) && recs.empty());  // none
  TEST_ASSERT_FALSE(camNvrRecordings("{\"Name\":\"OPLogQuery\",\"Ret\":100}", recs));
  TEST_ASSERT_TRUE(camNvrRecordings("{\"Name\":\"\",\"Ret\":119,\"SessionID\":\"0x262\"}", recs) && recs.empty());  // as the real one
  std::vector<CamNvrMotion> motion;
  size_t entries = 0;
  long long last = -1;
  TEST_ASSERT_TRUE(
      camNvrLog("{\"Name\":\"OPLogQuery\",\"OPLogQuery\":["
                "{\"Data\":\"MotionDetect,9\",\"Position\":2010,\"Time\":\"2026-12-04 16:33:37\",\"Type\":\"EventStart\",\"User\":\"System\"},"
                "{\"Data\":\"MotionDetect,9\",\"Position\":2011,\"Time\":\"2026-12-04 16:33:39\",\"Type\":\"EventStop\",\"User\":\"System\"},"
                "{\"Data\":\"LossDetect,5\",\"Position\":2012,\"Time\":\"2026-12-04 16:34:00\",\"Type\":\"EventStart\",\"User\":\"System\"},"
                "{\"Data\":\"MotionDetect,99\",\"Position\":2013,\"Time\":\"2026-12-04 16:34:00\",\"Type\":\"EventStart\"},"
                "{\"Data\":\"\",\"Position\":2014,\"Time\":\"2026-12-04 16:35:00\",\"Type\":\"LogIn\",\"User\":\"admin\"}],"
                "\"Ret\":100}",
                motion, entries, last));
  TEST_ASSERT_EQUAL(5, (int)entries);
  TEST_ASSERT_EQUAL(2014, (int)last);
  TEST_ASSERT_EQUAL(2, (int)motion.size());  // video loss, a channel past 64 and a login are not motion
  TEST_ASSERT_TRUE(motion[0].channel == 9 && motion[0].start && !motion[1].start);
  TEST_ASSERT_EQUAL(2, (int)(motion[1].at - motion[0].at));
  TEST_ASSERT_FALSE(camNvrLog("{\"Name\":\"OPFileQuery\"}", motion, entries, last));
}

static void the_nvrs_week_is_counted_and_worded() {
  CamNvrStats s;
  TEST_ASSERT_TRUE(camNvrTimeRead("2026-12-04 00:00:00", s.from) && camNvrTimeRead("2026-12-05 00:00:00", s.to));
  size_t entries = 0;
  long long last = -1;
  // Oldest first, as the NVR gives it: channel 5 lost from before the span until 00:10, then twice more, the last still
  // on at the end; 6 covered for 30 s; motion on 9 and on the hub's 16; a restart and a disk cleared.
  TEST_ASSERT_TRUE(
      camNvrLogStats("{\"Name\":\"OPLogQuery\",\"OPLogQuery\":["
                     "{\"Data\":\"LossDetect,5\",\"Position\":1,\"Time\":\"2026-12-04 00:10:00\",\"Type\":\"EventStop\"},"
                     "{\"Data\":\"LossDetect,5\",\"Position\":2,\"Time\":\"2026-12-04 01:00:00\",\"Type\":\"EventStart\"},"
                     "{\"Data\":\"LossDetect,5\",\"Position\":3,\"Time\":\"2026-12-04 01:20:00\",\"Type\":\"EventStop\"},"
                     "{\"Data\":\"BlindDetect,6\",\"Position\":4,\"Time\":\"2026-12-04 02:00:00\",\"Type\":\"EventStart\"},"
                     "{\"Data\":\"BlindDetect,6\",\"Position\":5,\"Time\":\"2026-12-04 02:00:30\",\"Type\":\"EventStop\"},"
                     "{\"Data\":\"MotionDetect,9\",\"Position\":6,\"Time\":\"2026-12-04 03:00:00\",\"Type\":\"EventStart\"},"
                     "{\"Data\":\"MotionDetect,9\",\"Position\":7,\"Time\":\"2026-12-04 03:00:05\",\"Type\":\"EventStop\"},"
                     "{\"Data\":\"MotionDetect,16\",\"Position\":8,\"Time\":\"2026-12-04 03:00:06\",\"Type\":\"EventStart\"},"
                     "{\"Data\":\"2026-12-04 04:00:00\",\"Position\":9,\"Time\":\"2026-12-04 04:01:00\",\"Type\":\"Reboot\"},"
                     "{\"Data\":\"/mnt/idea0\",\"Position\":10,\"Time\":\"2026-12-04 05:00:00\",\"Type\":\"ClearDriver\"},"
                     "{\"Data\":\"LossDetect,5\",\"Position\":11,\"Time\":\"2026-12-04 23:00:00\",\"Type\":\"EventStart\"},"
                     "{\"Data\":\"\",\"Position\":12,\"Time\":\"2026-12-04 23:30:00\",\"Type\":\"LogIn\"}],\"Ret\":100}",
                     s, entries, last));
  TEST_ASSERT_EQUAL(12, (int)entries);
  TEST_ASSERT_EQUAL(12, (int)last);
  camNvrStatsEnd(s);
  CamNvrChannelStats& five = s.channel(5);
  TEST_ASSERT_EQUAL(3, (int)five.lossCount);
  TEST_ASSERT_EQUAL(600 + 1200 + 3600, (int)five.lossS);  // from the span's start, a whole one, and up to its end
  TEST_ASSERT_TRUE(s.channel(6).blindCount == 1 && s.channel(6).blindS == 30);
  TEST_ASSERT_TRUE(s.channel(9).motionCount == 1 && s.channel(16).motionCount == 1);
  TEST_ASSERT_TRUE(s.restarts == 1 && s.diskCleared == 1);
  TEST_ASSERT_FALSE(camNvrLogStats("{\"Name\":\"OPFileQuery\"}", s, entries, last));

  // Video lost twice with no "back" between, as around the NVR's restart: the recordings tell whether it came back.
  for (bool cameBack : {true, false}) {
    CamNvrStats twice;
    camNvrTimeRead("2026-12-04 00:00:00", twice.from);
    camNvrTimeRead("2026-12-05 00:00:00", twice.to);
    TEST_ASSERT_TRUE(
        camNvrLogStats("{\"Name\":\"OPLogQuery\",\"OPLogQuery\":["
                       "{\"Data\":\"LossDetect,7\",\"Position\":1,\"Time\":\"2026-12-04 01:00:00\",\"Type\":\"EventStart\"},"
                       "{\"Data\":\"LossDetect,7\",\"Position\":2,\"Time\":\"2026-12-04 02:00:00\",\"Type\":\"EventStart\"},"
                       "{\"Data\":\"LossDetect,7\",\"Position\":3,\"Time\":\"2026-12-04 03:00:00\",\"Type\":\"EventStop\"}],\"Ret\":100}",
                       twice, entries, last));
    TEST_ASSERT_EQUAL(1, (int)twice.doubts.size());
    TEST_ASSERT_EQUAL(7, twice.doubts[0].channel);
    TEST_ASSERT_EQUAL(3600, (int)(twice.doubts[0].again - twice.doubts[0].lost));
    std::vector<CamNvrRecording> recs;
    CamNvrRecording cut, back;  // the file the loss cut short, and, when it came back, one from 01:30
    cut.begin = twice.doubts[0].lost - 60;
    cut.end = twice.doubts[0].lost + 3;
    back.begin = twice.doubts[0].lost + 1800;
    back.end = twice.doubts[0].again;
    recs.push_back(cut);
    if (cameBack) recs.push_back(back);
    camNvrStatsBack(twice, twice.doubts[0], recs);
    camNvrStatsEnd(twice);
    CamNvrChannelStats& seven = twice.channel(7);
    TEST_ASSERT_EQUAL(cameBack ? 2 : 1, (int)seven.lossCount);
    TEST_ASSERT_EQUAL(cameBack ? 1800 + 3600 : 7200, (int)seven.lossS);
  }

  // The disk in MB as hexadecimal text, its oldest recording; an empty slot and a time of "2000-00-00" count for nothing.
  TEST_ASSERT_TRUE(camNvrStorage(
      "{\"Name\":\"StorageInfo\",\"StorageInfo\":[{\"PartNumber\":1,\"Partition\":["
      "{\"NewStartTime\":\"2026-12-02 13:00:57\",\"OldStartTime\":\"2000-00-00 00:00:00\",\"RemainSpace\":\"0x00000190\",\"Status\":0,"
      "\"TotalSpace\":\"0x000003E8\"},"
      "{\"NewStartTime\":\"0000-00-00 00:00:00\",\"RemainSpace\":\"0x00000000\",\"Status\":0,\"TotalSpace\":\"0x00000000\"}]}],\"Ret\":100}",
      s));
  TEST_ASSERT_TRUE(s.storageRead && s.disks == 1 && s.diskErrors == 0 && s.totalMb == 1000 && s.freeMb == 400);
  TEST_ASSERT_EQUAL_STRING("2026-12-02 13:00:57", camNvrTimeText(s.oldest).c_str());
  // Which channels record, and the video lost now as a mask of channels.
  TEST_ASSERT_TRUE(
      camNvrWorkState("{\"Name\":\"WorkState\",\"WorkState\":{\"AlarmState\":{\"VideoLoss\":16},\"ChannelState\":["
                      "{\"Bitrate\":4734,\"Record\":true},{\"Bitrate\":0,\"Record\":false},{\"Bitrate\":266,\"Record\":true},"
                      "{\"Bitrate\":0,\"Record\":false},{\"Bitrate\":0,\"Record\":false}]},\"Ret\":100}",
                      s));
  TEST_ASSERT_TRUE(s.stateRead && s.recording.size() == 2 && s.recording[1] == 3);
  TEST_ASSERT_TRUE(s.lossNow.size() == 1 && s.lossNow[0] == 5);

  CamNvrReport r;
  r.stats = &s;
  r.cameras = {1, 2, 5};
  r.hubChannel = 16;
  r.nameOf = [](int c) { return c == 5 ? std::string("Workshop") : c == 6 ? std::string("Gate") : "camera " + std::to_string(c); };
  std::string day = camNvrDailyText(r), week = camNvrWeeklyText(r);
  TEST_ASSERT_EQUAL_STRING(
      "📹 NVR\n"
      "• Not recording: camera 2, Workshop\n"
      "• No video now: Workshop\n"
      "• Video lost: Workshop, 3 times, 1 h 30 min in all\n"
      "• Covered: Gate, 1 time, 1 min in all\n"
      "• Restarted 1 time\n"
      "• Its disk was cleared",
      day.c_str());
  TEST_ASSERT_TRUE(week.find("📹 NVR\n• Disk 40% free, recordings for the last 2 days\n") == 0);
  TEST_ASSERT_TRUE(week.find("• Motion: camera 9 (1)") != std::string::npos);  // the hub's own channel is not a camera's motion
  r.why = "could not reach the NVR";
  TEST_ASSERT_EQUAL_STRING("📹 The NVR could not be read: could not reach the NVR", camNvrDailyText(r).c_str());
  CamNvrStats fine;
  fine.stateRead = true;
  fine.recording = {1, 2};
  CamNvrReport ok;
  ok.stats = &fine;
  ok.cameras = {1, 2};
  ok.nameOf = [](int c) { return std::to_string(c); };
  TEST_ASSERT_EQUAL_STRING("📹 NVR: no problems", camNvrDailyText(ok).c_str());
  // A loss of under 10 minutes in the day is not worth the daily check; the week names it.
  fine.channel(1).lossCount = 1;
  fine.channel(1).lossS = 120;
  TEST_ASSERT_EQUAL_STRING("📹 NVR: no problems", camNvrDailyText(ok).c_str());
  TEST_ASSERT_TRUE(camNvrWeeklyText(ok).find("• Video lost: 1, 1 time, 2 min in all") != std::string::npos);
  // Several cameras: a line each, under the heading.
  fine.channel(2).lossCount = 2;
  fine.channel(2).lossS = 7200;
  TEST_ASSERT_TRUE(camNvrWeeklyText(ok).find("• Video lost:\n   ◦ 2, 2 times, 2 h 0 min in all\n   ◦ 1, 1 time, 2 min in all") != std::string::npos);
}

static void the_nvrs_cameras_are_read_from_its_settings() {
  const char* devices =
      "{\"Name\":\"NetWork.RemoteDeviceV3\",\"NetWork.RemoteDeviceV3\":["
      "{\"Enable\":true,\"Decoder\":[{\"IPAddress\":\"192.168.8.224\",\"Port\":34567,\"Protocol\":\"TCP\",\"UserName\":\"admin\",\"PassWord\":\"s1\"}"
      "]},"
      "{\"Enable\":true,\"Decoder\":[{\"IPAddress\":\"192.168.8\",\"Port\":80,\"Protocol\":\"ONVIF\"}]},"
      "{\"Enable\":false,\"Decoder\":[{\"IPAddress\":\"192.168.8.9\",\"Port\":80,\"Protocol\":\"ONVIF\"}]},"
      "{\"Enable\":true,\"Decoder\":[{\"IPAddress\":\"192.168.8.232\",\"Port\":80,\"Protocol\":\"ONVIF\",\"UserName\":\"admin\",\"PassWord\":\"s4\"}]"
      "}],"
      "\"Ret\":100}";
  std::vector<CamNvrCamera> cams;
  TEST_ASSERT_TRUE(camNvrCameras(devices, "{\"ChannelTitle\":[\"D01\",\"D02\",\"D03\",\"Gate\"],\"Ret\":100}", cams));
  TEST_ASSERT_EQUAL(2, (int)cams.size());  // the cut-short address and the channel turned off are left out
  TEST_ASSERT_EQUAL(1, cams[0].channel);
  TEST_ASSERT_EQUAL_STRING("D01", cams[0].name.c_str());
  TEST_ASSERT_EQUAL(34567, cams[0].port);
  TEST_ASSERT_EQUAL(4, cams[1].channel);
  TEST_ASSERT_EQUAL_STRING("Gate", cams[1].name.c_str());
  TEST_ASSERT_EQUAL_STRING("192.168.8.232", cams[1].ip.c_str());
  TEST_ASSERT_EQUAL_STRING("s4", cams[1].password.c_str());
  TEST_ASSERT_TRUE(camNvrCameras(devices, "", cams) && cams[1].name == "Channel 4");  // no titles: named for the channel
  TEST_ASSERT_FALSE(camNvrCameras("{\"Ret\":100}", "", cams));
}

// Digest as Python's hashlib works it out for the same values; Basic as RFC 7617 has it.
static void a_cameras_login_is_answered() {
  std::string a = camHttpAuthorization("Digest realm=\"cam\", nonce=\"n0nce\", qop=\"auth\", opaque=\"op\"", "GET", "/cgi-bin/snapshot.cgi", "admin",
                                       "secret", "c1");
  TEST_ASSERT_TRUE(a.find("response=\"dda9e3dbcfe8a6079728c749479d9dc4\"") != std::string::npos);
  TEST_ASSERT_TRUE(a.find("qop=auth, nc=00000001, cnonce=\"c1\"") != std::string::npos && a.find("opaque=\"op\"") != std::string::npos);
  a = camHttpAuthorization("Digest realm=\"cam\", nonce=\"n0nce\"", "GET", "/cgi-bin/snapshot.cgi", "admin", "secret", "c1");
  TEST_ASSERT_TRUE(a.find("response=\"1ac433f6fcbb92193486cff244a55de8\"") != std::string::npos && a.find("qop") == std::string::npos);
  TEST_ASSERT_EQUAL_STRING("Basic YWRtaW46c2VjcmV0", camHttpAuthorization("Basic realm=\"cam\"", "GET", "/", "admin", "secret", "").c_str());
  TEST_ASSERT_TRUE(camHttpAuthorization("Bearer x", "GET", "/", "admin", "secret", "").empty());
  // ONVIF's login, as the hub's own check reads one.
  std::string soap = "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\">" +
                     camWsseHeader("admin", "secret", "0123456789abcdef", "2026-12-03T10:00:00Z") + "<s:Body><GetProfiles/></s:Body></s:Envelope>";
  TEST_ASSERT_TRUE(camWsseValid(soap, "admin", "secret"));
  TEST_ASSERT_FALSE(camWsseValid(soap, "admin", "other"));
}

static void onvif_answers_give_the_picture_address() {
  TEST_ASSERT_EQUAL_STRING("http://192.168.8.232/onvif/Media",
                           camOnvifMediaAddress("<tds:GetCapabilitiesResponse><tt:Media><tt:XAddr>http://192.168.8.232/onvif/Media</tt:XAddr>"
                                                "</tt:Media></tds:GetCapabilitiesResponse>")
                               .c_str());
  // Each profile, in order: the closing tags and the response's own name passed by.
  std::vector<std::string> profiles = camOnvifProfiles(
      "<trt:GetProfilesResponse><trt:Profiles fixed=\"true\" token=\"MainStreamToken\"><tt:Name>m</tt:Name>"
      "</trt:Profiles><trt:Profiles token=\"Sub\"/><trt:Profiles token=\"Third\"/></trt:GetProfilesResponse>",
      2);
  TEST_ASSERT_EQUAL(2, profiles.size());  // no more than asked for
  TEST_ASSERT_EQUAL_STRING("MainStreamToken", profiles[0].c_str());
  TEST_ASSERT_EQUAL_STRING("Sub", profiles[1].c_str());
  TEST_ASSERT_TRUE(camOnvifProfiles("<trt:GetProfilesResponse></trt:GetProfilesResponse>", 4).empty());
  TEST_ASSERT_EQUAL_STRING("http://192.168.8.5/snap.jpg?a=1&b=2",
                           camOnvifSnapshotUri("<trt:MediaUri><tt:Uri>http://192.168.8.5/snap.jpg?a=1&amp;b=2</tt:Uri></trt:MediaUri>").c_str());
  TEST_ASSERT_TRUE(camOnvifSnapshotUri("<trt:MediaUri><tt:Uri></tt:Uri></trt:MediaUri>").empty());  // as camera 12 gives: none
}

// A picture's width and height, from its start of frame, past the other parts before it, so the largest of a camera's
// pictures is known for its main stream.
static void a_jpeg_gives_its_size() {
  const unsigned char baseline[] = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x04, 'J',  'F',  0xFF, 0xDB, 0x00, 0x03, 0x00, 0xFF,
                                    0xC0, 0x00, 0x0B, 0x08, 0x01, 0x68, 0x02, 0x80, 0x03, 0x01, 0x22, 0x00, 0xFF, 0xD9};
  int w = 0, h = 0;
  TEST_ASSERT_TRUE(camJpegSize(std::string((const char*)baseline, sizeof(baseline)), w, h));
  TEST_ASSERT_EQUAL(640, w);
  TEST_ASSERT_EQUAL(360, h);
  const unsigned char progressive[] = {0xFF, 0xD8, 0xFF, 0xC4, 0x00, 0x02, 0xFF, 0xC2, 0x00, 0x0B, 0x08, 0x00, 0xB4, 0x01, 0x40, 0x03, 0x01};
  TEST_ASSERT_TRUE(camJpegSize(std::string((const char*)progressive, sizeof(progressive)), w, h));  // Huffman tables are not a frame
  TEST_ASSERT_EQUAL(320, w);
  TEST_ASSERT_EQUAL(180, h);
  const unsigned char none[] = {0xFF, 0xD8, 0xFF, 0xE0, 'a', ' ', 'p', 'i', 'c', 0xFF, 0xD9};  // as the e2e cameras' JPEG
  TEST_ASSERT_FALSE(camJpegSize(std::string((const char*)none, sizeof(none)), w, h));
  const unsigned char cut[] = {0xFF, 0xD8, 0xFF, 0xC0, 0x00, 0x0B, 0x08, 0x01};
  TEST_ASSERT_FALSE(camJpegSize(std::string((const char*)cut, sizeof(cut)), w, h));
  TEST_ASSERT_FALSE(camJpegSize("not a picture", w, h));
}

void runTextTests() {
  RUN_TEST(each_notification_has_one_wording);
  RUN_TEST(durations_read_as_people_say_them);
  RUN_TEST(numbers_are_read_whole_and_within_range);
  RUN_TEST(json_writer_places_commas_and_brackets);
  RUN_TEST(json_writer_escapes_any_text);
  RUN_TEST(long_names_are_cut_between_characters);
  RUN_TEST(the_daily_check_says_what_matters);
  RUN_TEST(messages_can_be_in_portuguese);
  RUN_TEST(each_language_has_every_event_name);
  RUN_TEST(the_weekly_summary_says_what_matters);
  RUN_TEST(every_event_kind_has_its_own_name);
  RUN_TEST(json_reader_reads_what_telegram_sends);
  RUN_TEST(json_reader_refuses_what_is_not_json);
  RUN_TEST(telegram_tokens_and_chats_are_checked);
  RUN_TEST(telegram_messages_are_sendmessage_bodies);
  RUN_TEST(telegram_photos_are_sendphoto_bodies);
  RUN_TEST(telegram_answers_say_what_to_do);
  RUN_TEST(telegram_chats_are_found_from_the_bots_messages);
  RUN_TEST(netip_messages_are_built_and_read_and_only_reading_ones_sent);
  RUN_TEST(the_nvrs_clock_recordings_and_log_are_read);
  RUN_TEST(an_answers_header_ends_at_its_first_empty_line);
  RUN_TEST(the_nvrs_week_is_counted_and_worded);
  RUN_TEST(the_nvrs_cameras_are_read_from_its_settings);
  RUN_TEST(a_cameras_login_is_answered);
  RUN_TEST(onvif_answers_give_the_picture_address);
  RUN_TEST(a_jpeg_gives_its_size);
  RUN_TEST(a_version_is_its_release_and_build);
  RUN_TEST(the_outside_checks_address_is_checked_and_its_failure_address_made);
  RUN_TEST(the_outside_check_calls_on_time);
  RUN_TEST(the_daily_check_says_when_the_outside_check_fails);
  RUN_TEST(telegram_updates_are_read);
  RUN_TEST(telegram_commands_do_what_they_say);
  RUN_TEST(telegram_snap_and_sensors_answer);
  RUN_TEST(telegram_alert_buttons_do_what_they_say);
}
