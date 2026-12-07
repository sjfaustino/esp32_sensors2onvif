// The API's notification routes: the webhook, ntfy or Gotify, a Telegram bot, and Home Assistant's MQTT broker.
#include "cam_web_server.h"
#include "cam_number.h"
#include "cam_text.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "cam_auth.h"
#include "cam_frames.h"
#include "cam_net.h"
#include "cam_soap.h"
#include "cam_solar.h"
#include "cam_web.h"
#include "cam_server_internal.h"
#include "cam_web_checks.h"

void CamWeb::getWebhook(const ApiRequest& r) {
  HttpConn& c = r.c;
  reply(c, 200, JSON_TYPE, webhook_.pageJson());
}

void CamWeb::postWebhook(const ApiRequest& r) {
  HttpConn& c = r.c;
  CamWebhook w;
  w.url = r.field("url");
  std::string format = r.field("format");
  w.format = format == "text" ? CAM_HOOK_TEXT : format == "ntfy" ? CAM_HOOK_NTFY : format == "gotify" ? CAM_HOOK_GOTIFY : CAM_HOOK_JSON;
  w.token = r.field("token");  // left blank keeps the saved one, as the page never shows it
  if (w.token.empty() && r.field("forget") != "1") w.token = webhook_.settings().token;
  w.alerts = r.field("alerts") == "1";
  w.problems = r.field("problems") == "1";
  w.telegramToken = r.field("tgtoken");  // the same: left blank, the saved one is kept unless tgforget=1
  if (w.telegramToken.empty() && r.field("tgforget") != "1") w.telegramToken = webhook_.settings().telegramToken;
  w.telegramChat = r.field("tgchat");
  w.telegramCommands = r.field("tgcmd") == "1";
  w.telegramDisarm = w.telegramCommands && r.field("tgdis") == "1";  // only with commands
  w.checkUrl = webhook_.settings().checkUrl;                         // the outside check is saved on its own: POST /api/checkin
  w.checkEveryMin = webhook_.settings().checkEveryMin;
  std::string language = r.field("language");  // "en", or a language the build put in; left out keeps the one saved
  w.language = language.empty() ? webhook_.settings().language : language;
  std::string daily = r.field("daily"), weekDay = r.field("weekday"), weekMinute = r.field("weekminute");
  HttpUrl u;
  bool urlOk = camSettingValid("net.hook", w.url) && (w.url.empty() || parseHttpUrl(w.url, u));
  if (!language.empty() && !camTextLanguageKnown(language)) {
    c.out = jsonFail(400, "the hub has no such language");
  } else if (!format.empty() && format != "json" && format != "text" && format != "ntfy" && format != "gotify") {
    c.out = jsonFail(400, "the format must be json, text, ntfy or gotify");
  } else if (!urlOk) {
    c.out = jsonFail(400, "enter an address like http://192.168.1.10:8123/path, with an IP address, not a name, and http, not https");
  } else if (w.format == CAM_HOOK_NTFY && !w.url.empty() && (u.path.size() < 2 || u.path.find('?') != std::string::npos)) {
    c.out = jsonFail(400, "for ntfy, end the address with the topic, as in http://192.168.1.10/alarm");
  } else if (!camSettingValid("net.hooktk", w.token)) {
    c.out = jsonFail(400, "the token must be up to 64 letters, digits, dots, hyphens and underscores");
  } else if (w.format == CAM_HOOK_GOTIFY && !w.url.empty() && w.token.empty()) {
    c.out = jsonFail(400, "Gotify needs the application's token");
  } else if (!camSettingValid("net.tgtok", w.telegramToken)) {
    c.out = jsonFail(400, "that is not a bot token: copy the whole of it from @BotFather, as 123456789:AAH...");
  } else if (!camSettingValid("net.tgchat", w.telegramChat)) {
    c.out = jsonFail(400, "the chat must be its number, as Find my chat gives it");
  } else if (!daily.empty() && !settingInt("net.hookdy", daily, w.dailyMinute)) {
    c.out = jsonFail(400, "the daily check's time must be 0 to 1439 minutes after midnight, or -1 for none");
  } else if (!weekDay.empty() && !settingInt("net.hookwd", weekDay, w.weeklyDay)) {
    c.out = jsonFail(400, "the weekly summary's day must be 0 for Sunday to 6, or -1 for none");
  } else if (!weekMinute.empty() && !settingInt("net.hookwm", weekMinute, w.weeklyMinute)) {
    c.out = jsonFail(400, "the weekly summary's time must be 0 to 1439 minutes after midnight");
  } else {
    bool ok = store_->webhookSave(w);
    if (ok) webhook_.setSettings(w);
    c.out = saved(ok, "could not save the notification settings");
  }
}

// The outside check (cam_checkin.h): its address, left blank to keep the saved one unless forget=1, and how often.
void CamWeb::postCheckIn(const ApiRequest& r) {
  HttpConn& c = r.c;
  CamWebhook w = webhook_.settings();
  std::string url = r.field("url"), every = r.field("every");
  if (!url.empty() || r.field("forget") == "1") w.checkUrl = url;
  if (!camSettingValid("net.chkurl", w.checkUrl)) {
    c.out = jsonFail(400, "enter the check's whole address, starting with https:// or http://, as the service gives it");
  } else if (!every.empty() && !settingInt("net.chkmin", every, w.checkEveryMin)) {
    c.out = jsonFail(400, "how often must be 1 to 60 minutes");
  } else {
    bool ok = store_->webhookSave(w);
    if (ok) webhook_.setSettings(w);
    c.out = saved(ok, "could not save the outside check");
  }
}

void CamWeb::postCheckInTest(const ApiRequest& r) {
  HttpConn& c = r.c;
  c.out = webhook_.checkNow() ? jsonOk(JSON_OK) : jsonFail(400, "save the check's address first");
}

// The weather for the solar forecast (cam_solar.h): where the hub is, how its last reading went, and the days it has.
void CamWeb::getWeather(const ApiRequest& r) {
  HttpConn& c = r.c;
  const CamWeather& w = webhook_.weather();
  int64_t at = w.resultAt();
  std::string body = jsonObject([&](CamJson& j) {
    j.str("place", webhook_.settings().place).flag("on", w.on()).flag("busy", w.busy()).str("last", w.result());
    j.str("lastAt", at >= CAM_CLOCK_VALID_AFTER, at >= CAM_CLOCK_VALID_AFTER ? iso((time_t)at) : std::string());
    j.str("today", alarm_.localDay(chip_->wallTime()) != 0, camDateText(alarm_.localDay(chip_->wallTime()))).array("days");
    for (const CamWeatherDay& d : w.days())
      j.object()
          .str("date", camDateText(d.day))
          .num("centiMj", d.centiMj >= 0, d.centiMj)
          .num("sunrise", d.sunrise >= 0, d.sunrise)
          .num("sunset", d.sunset >= 0, d.sunset)
          .end();
    j.end();
  });
  reply(c, 200, JSON_TYPE, body);
}

// Where the hub is: place as "37.0194,-7.9304", or empty with forget=1 for none.
void CamWeb::postWeather(const ApiRequest& r) {
  HttpConn& c = r.c;
  CamWebhook w = webhook_.settings();
  std::string place = r.field("place");
  if (!place.empty() || r.field("forget") == "1") w.place = place;
  if (!camSettingValid("net.place", w.place)) {
    c.out = jsonFail(400, "enter the latitude and longitude, as 37.0194,-7.9304, with up to 4 decimals");
  } else {
    bool ok = store_->webhookSave(w);
    if (ok) webhook_.setSettings(w);
    c.out = saved(ok, "could not save the place");
  }
}

void CamWeb::postWeatherTest(const ApiRequest& r) {
  HttpConn& c = r.c;
  c.out = webhook_.weatherNow() ? jsonOk(JSON_OK) : jsonFail(400, "save the hub's place first");
}

void CamWeb::postWebhookTest(const ApiRequest& r) {
  HttpConn& c = r.c;
  if (!webhook_.sending()) {
    c.out = jsonFail(400, "save an address or a Telegram chat first");
  } else {
    std::string message = camText("Test from {0}", {cfg_.hostName});
    webhook_.queue("test", 3, message, jsonObject([&](CamJson& j) { j.str("event", "test").str("hub", cfg_.hostName).str("message", message); }));
    c.out = jsonOk(JSON_OK);
  }
}

// The weekly summary now, to see what it says.
void CamWeb::postWebhookWeekly(const ApiRequest& r) {
  HttpConn& c = r.c;
  if (!webhook_.sending())
    c.out = jsonFail(400, "save an address or a Telegram chat first");
  else
    c.out = saved(webhook_.weeklySummary(millis_(), true), "the hub's clock is not set, or it is short of memory");
}

// The chats that wrote to the bot, so its number need not be looked up: asked of Telegram, shown by GET /api/webhook.
void CamWeb::postTelegramFind(const ApiRequest& r) {
  HttpConn& c = r.c;
  c.out = webhook_.findChats() ? jsonOk(JSON_OK) : jsonFail(400, "save the bot's token first");
}

void CamWeb::getMqtt(const ApiRequest& r) {
  HttpConn& c = r.c;
  reply(c, 200, JSON_TYPE, mqtt_.pageJson());
}

void CamWeb::postMqtt(const ApiRequest& r) {
  HttpConn& c = r.c;
  std::string port = r.field("port");
  CamMqtt m;
  m.host = r.field("host");
  m.user = r.field("user");
  m.password = r.field("password");
  long long n = 1883;
  uint32_t ip;
  bool portOk = port.empty() || camSettingNumber("net.mqport", port, n);
  if (!m.host.empty() && !parseIpv4(m.host, ip)) {
    c.out = jsonFail(400, "enter the broker's IP address, such as 192.168.1.10; names are not supported");
  } else if (!portOk) {
    c.out = jsonFail(400, "the port must be 1 to 65535");
  } else if (!validMqttText(m.user) || !validMqttText(m.password)) {
    c.out = jsonFail(400, "the user name and password may have up to 64 characters");
  } else {
    m.port = (uint16_t)n;
    if (m.password.empty() && !m.user.empty()) m.password = mqtt_.settings().password;  // left blank, the saved one is kept
    if (m.user.empty()) m.password.clear();
    bool ok = store_->mqttSave(m);
    if (ok) mqtt_.setSettings(m, millis_());  // the new settings apply at once
    c.out = saved(ok, "could not save the MQTT settings");
  }
}
