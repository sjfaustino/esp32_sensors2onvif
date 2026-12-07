// Messages to a web address (Home Assistant, Node-RED, ntfy...) and to a Telegram bot: alerts, node problems, hub events,
// a daily check and a weekly summary. Both get the same messages, each from a queue of its own.
#pragma once
#include "cam_text.h"
#include <stdint.h>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include "cam_alarm.h"
#include "cam_checkin.h"
#include "cam_solar.h"
#include "cam_cameras.h"
#include "cam_nvr_report.h"
#include "cam_config.h"
#include "cam_hook_queue.h"
#include "cam_onvif_events.h"
#include "cam_post.h"

class CamWebhookSender {
 public:
  // cfg holds the start-up settings, which never change; what the pages change later is the part's own. It and the others outlive the sender.
  CamWebhookSender(const CamConfig& cfg, const CamAlarm& alarm, const CamSensorTable& table, CamChip& chip, const CamOnvifEvents& events,
                   CamMemoryFailures& failures)
      : cfg_(cfg),
        alarm_(alarm),
        table_(table),
        chip_(&chip),
        events_(events),
        failures_(failures),
        settings_(cfg.webhook),
        link_(cfg.telegram),
        listen_(cfg.telegramListen) {
    camSetTextLanguage(settings_.language);
    check_.set(settings_.checkUrl, settings_.checkEveryMin);
    weather_.set(settings_.place, cfg.weatherUrl);
  }
  // Queued if the settings want it. Out of memory drops the message, counted; the alert goes on.
  void notify(int id, CamEventKind kind, bool delayed);
  void notifyHub(CamEventKind kind, const std::string& detail, const std::string& message);
  // To each place set: the webhook in its format, and Telegram. title such as "alert"; priority 1 (news) to 5 (alert),
  // for ntfy and Gotify, and on Telegram 2 and under come without a sound.
  void queue(const std::string& title, int priority, const std::string& message, const std::string& json,
             const std::vector<std::vector<CamTelegramButton>>& buttons = {});
  // Begun at the minute the settings give; dailyStep sends it once the NVR has been read, or could not be.
  void dailyCheck(uint32_t now);
  void dailyStep(uint32_t now);
  // The NVR's cameras, through which the daily check and the weekly summary read the NVR's log and disk. Left unset,
  // they say nothing of the NVR's own state.
  void setCameras(CamCameras* cameras) { cameras_ = cameras; }
  static const uint32_t NVR_START_WAIT_MS = 3 * 60 * 1000;  // for the NVR's connection to be free, as for a photo
  static const uint32_t NVR_READ_WAIT_MS = 4 * 60 * 1000;   // for the reading itself
  // Begins the week's summary when due or forced; weeklyStep reads the history a little each pass. False without a clock
  // or memory.
  bool weeklySummary(uint32_t now, bool force);
  void weeklyStep(uint32_t now);
  void tick(uint32_t now, bool mayConnect);  // starts the next message, and takes Telegram's answer; mayConnect: a socket is free
  // Off the network nothing is tried, so a try is never spent where it could not get through: the messages wait.
  void setOnline(bool online) { online_ = online; }
  int waiting() const { return hooks_.count(); }  // messages not yet taken by the webhook's server
  bool telegramOn() const { return link_ && !settings_.telegramToken.empty() && !settings_.telegramChat.empty(); }
  bool sending() const { return !settings_.url.empty() || telegramOn(); }  // there is somewhere to send to
  // Its sockets, counted with the hub's: the messages', and the listening one's, open nearly all the time while on.
  int telegramBusy() const { return (link_ && link_->busy()) + (listen_ && listen_->busy()); }
  const std::string& telegramResult() const { return tg_.result(); }  // how its last message went
  // Asks Telegram which chats wrote to the bot; pageJson shows them. False without a saved token, or without a link.
  bool findChats();
  // Commands from the saved chat (cam_telegram_bot.h): heard on a link of their own, by asking Telegram for what is new,
  // each request held by Telegram until something comes or LISTEN_WAIT_S passes. The server takes them each pass.
  static const int LISTEN_WAIT_S = 25;
  bool listening() const { return listen_ && telegramOn() && settings_.telegramCommands; }
  std::vector<CamTelegramUpdate> takeUpdates() {
    std::vector<CamTelegramUpdate> out;
    out.swap(updates_);
    return out;
  }
  // Muting a sensor's alert messages (Telegram's and the web address's) for MUTE_MS, from the button under one of its
  // alerts. Its alerts still reach the NVR and the history, and Home Assistant; a restart ends every mute.
  static const uint32_t MUTE_MS = 60 * 60 * 1000;
  void mute(int id, uint32_t now);
  bool unmute(int id);                               // false when it was not muted
  long long mutedLeftS(int id, uint32_t now) const;  // -1 when not muted
  std::vector<int> muted(uint32_t now) const;        // the sensors muted now
  // A reply to the chat: kind 'm' sendMessage, 'a' answerCallbackQuery, 'e' editMessageText; queued as alerts are.
  void telegramReply(char kind, const std::string& body);
  // The outside check (cam_checkin.h): its calls go by Telegram's link, when no Telegram message is waiting to go.
  const CamCheckIn& checkIn() const { return check_; }
  bool checkNow();  // Send a check now; false without an address, or without a link
  // The weather for the solar forecast (cam_solar.h), fetched as the outside check is, after it.
  const CamWeather& weather() const { return weather_; }
  bool weatherNow();  // Fetch it now; false without a place, or without a link
  // Not protecting, as the pages say it: storage that could not be read, no NVR set, or the NVR not listening. While
  // so, each call tells the service something is wrong.
  bool notProtecting(uint32_t now) const;
  // A camera's picture, after its alert's message, to the Telegram chat: queued as an alert is. False without Telegram.
  bool queuePhoto(const std::string& caption, const std::string& jpeg);
  void watch(fd_set& rd, fd_set& wr, int& maxFd) const { post_.watch(rd, wr, maxFd); }
  void serve(fd_set& rd, fd_set& wr, uint32_t now);
  int fd() const { return post_.fd(); }
  const std::string& result() const { return hooks_.result(); }  // how the last message went; empty before the first
  std::string pageJson();
  const CamWebhook& settings() const { return settings_; }
  void setSettings(const CamWebhook& w) {  // a message already waiting goes to the new address, as it was worded
    settings_ = w;
    if (!telegramOn()) tg_.clear();  // nowhere to go
    camSetTextLanguage(w.language);  // the language of every message from here on, Home Assistant's too
    check_.set(w.checkUrl, w.checkEveryMin);
    weather_.set(w.place, cfg_.weatherUrl);
    menuWanted_ = true;  // the / menu set again, as the token or the language may have changed
  }

  std::vector<std::string> sensorProblems() const;  // as "Gate: silent", translated

 private:
  void droppedForMemory();
  void start(uint32_t now);
  void telegramTick(uint32_t now, bool mayConnect);

  const CamConfig& cfg_;
  const CamAlarm& alarm_;
  const CamSensorTable& table_;
  CamChip* chip_;
  const CamOnvifEvents& events_;  // whether the NVR is listening, for the daily check
  CamMemoryFailures& failures_;
  CamWebhook settings_;
  CamPost post_;
  bool online_ = true;
  CamHookQueue hooks_;
  bool dailySent_ = false;  // and when, so the minute it is due sends one
  uint32_t dailySentAt_ = 0;
  bool weeklySent_ = false;
  uint32_t weeklySentAt_ = 0;
  // Reading the NVR for a daily check or a weekly summary: one at a time, as the NVR's connection is one.
  struct NvrAsk {
    time_t from = 0, to = 0;  // the hub's clock
    uint32_t since = 0;       // when it was wanted
    bool started = false;
    std::string why;  // when done: empty when read, else why not, in English
  };
  bool nvrWanted() const;
  bool nvrStep(NvrAsk& a, uint32_t now);  // true once read, or given up
  CamNvrReport nvrReport(const NvrAsk& a) const;
  CamCameras* cameras_ = nullptr;
  const NvrAsk* nvrUser_ = nullptr;  // whose reading the cameras' last one is
  struct DailyWork {
    CamDailyCheck d;
    CamHealth health;
    time_t t = 0;
    bool askNvr = false;
    NvrAsk nvr;
  };
  std::unique_ptr<DailyWork> daily_;
  void dailyFinish(DailyWork& w);
  struct WeeklyWork {  // a summary under way
    CamWeeklySummary s;
    bool scanned = false, askNvr = false;
    NvrAsk nvr;
    CamHistoryScan scan;
    std::map<std::string, int> perSensor;
    std::map<std::string, std::string> names;
    time_t t = 0;
  };
  std::unique_ptr<WeeklyWork> weekly_;
  CamTelegramLink* link_;
  CamHookQueue tg_;  // Telegram's messages: sendMessage's JSON, or "p", the boundary and sendPhoto's body
  enum TelegramAsk : uint8_t { TG_NONE, TG_SEND, TG_FIND, TG_CHECK, TG_WEATHER };
  CamCheckIn check_;
  CamWeather weather_;
  std::map<int, uint32_t> mutes_;  // by sensor, when its mute was set; over once MUTE_MS have passed
  CamTelegramLink* listen_;
  enum ListenAsk : uint8_t { LISTEN_NONE, LISTEN_POLL, LISTEN_MENU };
  ListenAsk listenAsk_ = LISTEN_NONE;
  long long offset_ = -1;  // -1 until the first answer: commands sent while not listening are passed over
  bool menuWanted_ = true;
  // After a failure, not asked again for listenWait_ from listenFailedAt_; 0 for no wait. Kept as a span, not a time to
  // reach, so it holds wherever the millisecond count starts and across its wrap.
  uint32_t listenFailedAt_ = 0, listenWait_ = 0;
  std::string listenResult_;  // "" before any, "listening", or why not, in English
  std::vector<CamTelegramUpdate> updates_;
  std::vector<CamTelegramChat> seen_;  // the chats that wrote while listening, newest first, for Find my chat
  void listenTick(uint32_t now, bool mayConnect);
  uint32_t now_ = 0;             // the last pass's, for how long ago the last check-in was
  TelegramAsk tgAsk_ = TG_NONE;  // what the link is doing for it
  bool findWanted_ = false;
  std::string findResult_;  // "" before any, "looking", "found", or why not
  std::vector<CamTelegramChat> chats_;
  void weeklyFinish(WeeklyWork& w, uint32_t now);
};
