// CamWebhookSender: messages to a web address of the user's choosing, such as Home Assistant, Node-RED or ntfy.
#include "cam_webhook.h"
#include "cam_telegram_bot.h"
#include "cam_nvr_report.h"
#include "cam_timing.h"
#include <string.h>
#include <time.h>
#include <map>
#include <new>
#include "cam_net.h"
#include "cam_rtp.h"
#include "cam_soap.h"
#include "cam_server_internal.h"

// Alerts and problems as chosen; an alert the NVR missed if either is, as a recording is missing.
void CamWebhookSender::notify(int id, CamEventKind kind, bool delayed) {
  const CamWebhook& w = settings_;
  bool wanted = kind == CAM_EVENT_REPORT                                          ? w.alerts
                : kind == CAM_EVENT_NOT_DELIVERED || kind == CAM_EVENT_TEST_ALERT ? w.alerts || w.problems
                                                                                  : w.problems;
  if (!sending() || !wanted) return;
  if (kind == CAM_EVENT_REPORT && mutedLeftS(id, now_) >= 0) return;  // muted: the NVR records it, no message
  try {
    std::string event = camEventName(kind, true, delayed);
    std::string sensor = table_.slotName(id), name = table_.slotOf(id).name;
    // By its name alone, as people know it; the node and input are in the JSON.
    std::string message = camEventMessage(kind, name.empty() ? sensor : name, "", S2O_AGE_UNKNOWN, delayed);
    const std::string& camera = table_.slotOf(id).settings.camera;
    if (!camera.empty()) message += "\n" + camText("Camera: {0}", {camera});
    int priority = kind == CAM_EVENT_REPORT || kind == CAM_EVENT_NOT_DELIVERED ? 5 : kind == CAM_EVENT_TEST_ALERT ? 3 : 4;
    uint8_t battery = table_.healthOf(id).battery;
    time_t now = chip_->wallTime();
    bool clockOk = now >= CAM_CLOCK_VALID_AFTER;
    // An alert's buttons on Telegram, while it listens for them: disarm (when allowed), mute this sensor, it was you.
    std::vector<std::vector<CamTelegramButton>> buttons;
    if (kind == CAM_EVENT_REPORT && listening()) {
      buttons.emplace_back();
      if (w.telegramDisarm) buttons.back().push_back({camText("Disarm"), "dq"});
      buttons.back().push_back({camText("Mute 1 h"), "m:" + sensor});
      buttons.back().push_back({camText("It was me"), "y:" + sensor});
    }
    queue(event + ": " + (name.empty() ? sensor : name), priority, message, jsonObject([&](CamJson& j) {
            j.str("event", event).str("sensor", sensor).str("name", name).num("battery", battery != S2O_BATTERY_UNKNOWN, battery);
            j.str("camera", camera);
            j.str("time", clockOk, clockOk ? iso(now) : std::string()).str("hub", cfg_.hostName).str("message", message);
          }),
          buttons);
  } catch (const std::bad_alloc&) {
    droppedForMemory();
  }
}

// The hub's own events, sent with node problems, in the same shape as the event history.
void CamWebhookSender::notifyHub(CamEventKind kind, const std::string& detail, const std::string& message) {
  const CamWebhook& w = settings_;
  if (!sending() || !w.problems) return;
  time_t now = chip_->wallTime();
  bool clockOk = now >= CAM_CLOCK_VALID_AFTER;
  // Arming and disarming are news; the rest of the hub's events are problems.
  int priority = kind == CAM_EVENT_ARMED || kind == CAM_EVENT_ARMED_HOME || kind == CAM_EVENT_DISARMED || kind == CAM_EVENT_NVR_BACK ? 2 : 4;
  try {
    queue(camEventName(kind, true, false), priority, message, jsonObject([&](CamJson& j) {
            j.str("event", camEventName(kind, true, false)).str("sensor", "hub").str("name", "").str("detail", detail).null("battery");
            j.str("time", clockOk, clockOk ? iso(now) : std::string()).str("hub", cfg_.hostName).str("message", message);
          }));
  } catch (const std::bad_alloc&) {
    droppedForMemory();
  }
}

// A message there was no memory for: counted as dropped, and as memory running out.
void CamWebhookSender::droppedForMemory() {
  failures_.note();
  hooks_.dropOne();
}

// Each sensor with a problem now, as "Gate: silent", for the daily check and the weekly summary.
std::vector<std::string> CamWebhookSender::sensorProblems() const {
  std::vector<std::string> out;
  for (int id = 1; id <= alarm_.board().count(); id++) {
    const CamSensorTable::Health& h = table_.healthOf(id);
    if (!table_.slotOf(id).used) continue;
    const CamSensorTable::Node& node = table_.nodeOf(id);
    const char* problem = h.silent           ? "silent"
                          : h.lowBattery     ? "low battery"
                          : node.notCharging ? "not charging"
                          : node.solarLow    ? "battery to run low"
                          : h.weak           ? "weak signal"
                          : h.refused        ? "messages refused"
                                             : nullptr;
    if (problem) out.push_back((table_.slotOf(id).name.empty() ? table_.slotName(id) : table_.slotOf(id).name) + ": " + camText(problem));
  }
  return out;
}

// Header lines can carry only plain text, so a title with anything else goes as an RFC 2047 word, which ntfy reads.
static std::string headerText(const std::string& s) {
  bool plain = true;
  for (char ch : s) plain = plain && (unsigned char)ch >= 0x20 && (unsigned char)ch < 0x7f;
  if (plain) return s;
  std::string clean;  // control characters, which could end the header, go
  for (char ch : s)
    if ((unsigned char)ch >= 0x20 && ch != 0x7f) clean += ch;
  return "=?UTF-8?B?" + base64((const uint8_t*)clean.data(), clean.size()) + "?=";
}

// Queued as 't' (text) or 'j' (JSON), its header lines, a zero byte and the body, so a settings change does not touch it.
void CamWebhookSender::queue(const std::string& title, int priority, const std::string& message, const std::string& json,
                             const std::vector<std::vector<CamTelegramButton>>& buttons) {
  const CamWebhook& w = settings_;
  // The message's first line is its heading, and the title where the format has one; title, the event's English name,
  // stays in the JSON, which automations match.
  (void)title;
  if (telegramOn())
    tg_.add(buttons.empty() ? camTelegramMessage(w.telegramChat, message, priority <= 2) : camTelegramButtons(w.telegramChat, message, buttons),
            priority);
  if (w.url.empty()) return;
  size_t line = message.find('\n');
  std::string heading = message.substr(0, line), body = line == std::string::npos ? heading : message.substr(line + 1);
  if (w.format == CAM_HOOK_NTFY) {
    static const char* const TAGS[] = {"", "information_source", "information_source", "white_check_mark", "warning", "rotating_light"};
    // ntfy shows its tag's icon before the title, so the heading's own goes.
    size_t space = heading.find(' ');
    std::string bare = space != std::string::npos && space <= 8 && (unsigned char)heading[0] >= 0x80 ? heading.substr(space + 1) : heading;
    std::string head = "Title: " + headerText(bare) + "\r\nPriority: " + std::to_string(priority) + "\r\nTags: " + TAGS[priority] + "\r\n";
    if (!w.token.empty()) head += "Authorization: Bearer " + w.token + "\r\n";
    hooks_.add('t' + head + '\0' + body, priority);
  } else if (w.format == CAM_HOOK_GOTIFY) {
    std::string head = w.token.empty() ? std::string() : "X-Gotify-Key: " + w.token + "\r\n";
    hooks_.add('j' + head + '\0' + jsonObject([&](CamJson& j) { j.str("title", heading).str("message", body).num("priority", priority * 2); }),
               priority);
  } else {
    hooks_.add(std::string(w.format == CAM_HOOK_TEXT ? "t" : "j") + '\0' + (w.format == CAM_HOOK_TEXT ? message : json), priority);
  }
}

void CamWebhookSender::tick(uint32_t now, bool mayConnect) {
  now_ = now;
  bool started = online_ && post_.idle() && hooks_.ready(now) && mayConnect;
  if (started) start(now);
  telegramTick(now, mayConnect && !started);  // one new socket a pass
  listenTick(now, mayConnect && !started);
}

void CamWebhookSender::mute(int id, uint32_t now) { mutes_[id] = now; }

bool CamWebhookSender::unmute(int id) {
  bool was = mutedLeftS(id, now_) >= 0;
  mutes_.erase(id);
  return was;
}

long long CamWebhookSender::mutedLeftS(int id, uint32_t now) const {
  auto m = mutes_.find(id);
  if (m == mutes_.end() || now - m->second >= MUTE_MS) return -1;
  return (long long)(MUTE_MS - (now - m->second) + 999) / 1000;
}

std::vector<int> CamWebhookSender::muted(uint32_t now) const {
  std::vector<int> out;
  for (const auto& m : mutes_)
    if (now - m.second < MUTE_MS) out.push_back(m.first);
  return out;
}

void CamWebhookSender::telegramReply(char kind, const std::string& body) {
  if (!telegramOn()) return;
  try {
    tg_.add(kind == 'm' ? body : std::string(1, kind) + body, 3);  // after alerts and problems, when the queue is full
  } catch (const std::bad_alloc&) {
    failures_.note();
  }
}

// Listening for commands: Telegram holds each request until an update comes or LISTEN_WAIT_S passes; the next goes as
// soon as the answer is in. The / menu is set first, once a change of settings may have changed it.
void CamWebhookSender::listenTick(uint32_t now, bool mayConnect) {
  if (!listen_) return;
  try {
    int status = 0;
    std::string answer;
    if (listenAsk_ != LISTEN_NONE) {
      if (!listen_->result(status, answer)) return;
      ListenAsk was = listenAsk_;
      listenAsk_ = LISTEN_NONE;
      if (!listening()) return;  // turned off meanwhile: what it heard is not acted on
      if (was == LISTEN_MENU) {
        if (status == 200) {
          menuWanted_ = false;
        } else {
          listenFailedAt_ = now;
          listenWait_ = 30000;
        }
        return;
      }
      std::vector<CamTelegramUpdate> got;
      long long next = offset_ < 0 ? 0 : offset_;
      if (status == 200 && camTelegramUpdates(answer, got, next)) {
        bool first = offset_ < 0;
        offset_ = next;
        listenResult_ = "listening";
        for (const CamTelegramUpdate& u : got) {
          bool known = false;
          for (const CamTelegramChat& c : seen_) known = known || c.id == u.chat;
          if (!known && seen_.size() < 8) seen_.insert(seen_.begin(), CamTelegramChat{u.chat, u.chatName});
          if (!first && updates_.size() < 20) updates_.push_back(u);  // the first answer's are from before: passed over
        }
        return;
      }
      // 409: another program reads this bot's updates, as two hubs with one bot would.
      listenResult_ = status == 0                      ? "could not reach Telegram"
                      : status == 409                  ? "another program reads this bot's messages, so commands are not heard"
                      : status == 401 || status == 404 ? "Telegram refused the bot's token"
                                                       : "Telegram did not answer as it should";
      listenFailedAt_ = now;
      listenWait_ = status == 409 ? 60000 : 30000;
      return;
    }
    if (!listening()) {
      offset_ = -1;  // when turned on again, what was sent meanwhile is passed over
      listenResult_.clear();
      return;
    }
    if (listenWait_ && now - listenFailedAt_ < listenWait_) return;
    listenWait_ = 0;
    if (!online_ || !mayConnect) return;
    if (menuWanted_) {
      if (listen_->send(camTelegramPath(settings_.telegramToken, "setMyCommands"), camTelegramCommandMenu(CamTelegramBot::menu()),
                        "application/json"))
        listenAsk_ = LISTEN_MENU;
      return;
    }
    if (listen_->send(camTelegramPath(settings_.telegramToken, "getUpdates"), camTelegramListenAsk(offset_, offset_ < 0 ? 0 : LISTEN_WAIT_S),
                      "application/json"))
      listenAsk_ = LISTEN_POLL;
  } catch (const std::bad_alloc&) {
    failures_.note();
  }
}

static const size_t BOUNDARY = 32;  // hex digits

bool CamWebhookSender::queuePhoto(const std::string& caption, const std::string& jpeg) {
  if (!telegramOn()) return false;
  try {
    std::string boundary;
    char hex[9];
    for (size_t i = 0; i < BOUNDARY / 8; i++) {
      uint32_t r = 0;
      chip_->random32(r);
      snprintf(hex, sizeof(hex), "%08lx", (unsigned long)r);
      boundary += hex;
    }
    tg_.add('p' + boundary + camTelegramPhoto(settings_.telegramChat, caption, jpeg, boundary), 4);  // after alerts, before the rest
    return true;
  } catch (const std::bad_alloc&) {
    droppedForMemory();
    return false;
  }
}

bool CamWebhookSender::checkNow() {
  if (!link_ || !check_.on()) return false;
  check_.sendNow();
  return true;
}

bool CamWebhookSender::weatherNow() {
  if (!link_ || !weather_.on()) return false;
  weather_.fetchNow();
  return true;
}

bool CamWebhookSender::notProtecting(uint32_t now) const { return cfg_.storageFailed || events_.nvrIp().empty() || !events_.nvrListening(now); }

bool CamWebhookSender::findChats() {
  if (!link_ || settings_.telegramToken.empty()) return false;
  if (listening()) {  // Telegram gives the updates to one reader: the chats seen while listening
    chats_ = seen_;
    findResult_ = chats_.empty() ? "no one has written to the bot yet: send it a message, then look again" : "found";
    return true;
  }
  findWanted_ = true;
  findResult_ = "looking";
  chats_.clear();
  return true;
}

// The link sends on its own task; here its answer is taken, and the next request handed to it.
void CamWebhookSender::telegramTick(uint32_t now, bool mayConnect) {
  if (!link_) return;
  try {
    int status = 0;
    std::string answer;
    if (tgAsk_ != TG_NONE) {
      if (!link_->result(status, answer)) return;
      TelegramAsk was = tgAsk_;
      tgAsk_ = TG_NONE;
      if (was == TG_CHECK) {
        check_.finished(now, status, chip_->wallTime());
        return;
      }
      if (was == TG_WEATHER) {
        weather_.finished(now, status, answer, chip_->wallTime());
        return;
      }
      if (was == TG_FIND) {
        std::vector<CamTelegramChat> chats;
        if (status == 200 && camTelegramChats(answer, chats))
          findResult_ = chats.empty() ? "no one has written to the bot yet: send it a message, then look again" : "found";
        else
          findResult_ = camTelegramReply(status, answer).result;
        chats_.swap(chats);
        return;
      }
      CamTelegramReply r = camTelegramReply(status, answer);
      if (r.outcome == CamTelegramReply::SENT) {
        tg_.takeOldest();
      } else if (r.outcome == CamTelegramReply::REFUSED) {
        tg_.refused();
      } else {
        tg_.failed(now);  // sent again in a while, as the webhook's are
        if (r.retryAfterS) tg_.waitAtLeast(now, r.retryAfterS * 1000);
      }
      tg_.noteResult(r.result, chip_->wallTime());
      return;
    }
    if (!online_ || !mayConnect) return;
    // The outside check, when no Telegram message is ready to go: one that is waits for no check-in, and a check-in
    // waits at most for the messages ready before it.
    bool messageReady = telegramOn() && tg_.ready(now);
    bool problem = notProtecting(now);
    if (!messageReady && !findWanted_ && check_.due(now, problem)) {
      if (link_->fetch(check_.address(problem), CamCheckIn::TIMEOUT_MS)) {
        check_.started(now, problem);
        tgAsk_ = TG_CHECK;
      }
      return;
    }
    // The weather likewise, after the check: a few times a day, so it is never what holds a message up.
    if (!messageReady && !findWanted_ && weather_.due(now)) {
      if (link_->fetch(weather_.url(), CamWeather::TIMEOUT_MS)) {
        weather_.started(now);
        tgAsk_ = TG_WEATHER;
      }
      return;
    }
    if (settings_.telegramToken.empty()) return;
    if (findWanted_) {
      findWanted_ = false;
      if (link_->send(camTelegramPath(settings_.telegramToken, "getUpdates"), camTelegramUpdatesAsk(), "application/json")) tgAsk_ = TG_FIND;
      return;
    }
    if (!telegramOn() || !tg_.ready(now)) return;
    const std::string& item = tg_.oldest();
    bool photo = !item.empty() && item[0] == 'p' && item.size() > 1 + BOUNDARY;
    // The replies to commands: a button press answered ('a'), the message with the buttons changed ('e').
    char kind = item.empty() ? 0 : item[0];
    bool sent = photo         ? link_->send(camTelegramPath(settings_.telegramToken, "sendPhoto"), item.substr(1 + BOUNDARY),
                                            camTelegramPhotoType(item.substr(1, BOUNDARY)))
                : kind == 'a' ? link_->send(camTelegramPath(settings_.telegramToken, "answerCallbackQuery"), item.substr(1), "application/json")
                : kind == 'e' ? link_->send(camTelegramPath(settings_.telegramToken, "editMessageText"), item.substr(1), "application/json")
                              : link_->send(camTelegramPath(settings_.telegramToken, "sendMessage"), item, "application/json");
    if (sent) tgAsk_ = TG_SEND;
  } catch (const std::bad_alloc&) {
    failures_.note();  // the answer is lost; the message waits, and goes again
  }
}

void CamWebhookSender::serve(fd_set& rd, fd_set& wr, uint32_t now) {
  if (!post_.idle() && post_.service(FD_ISSET(post_.fd(), &rd), FD_ISSET(post_.fd(), &wr), now)) {
    // A 4xx answer, but for a timeout or too many requests, is a refusal of the message itself: dropped, not sent again.
    const char* r = post_.result();
    bool refusal = strncmp(r, "HTTP 4", 6) == 0 && strcmp(r, "HTTP 408") != 0 && strcmp(r, "HTTP 429") != 0;
    if (post_.delivered())
      hooks_.takeOldest();
    else if (refusal)
      hooks_.refused();
    else
      hooks_.failed(now);                                  // as while its server restarts: sent again in a while
    hooks_.noteResult(post_.result(), chip_->wallTime());  // last, as the one step that needs memory: running out then loses only the note
  }
}

void CamWebhookSender::start(uint32_t now) {
  HttpUrl url;
  if (!parseHttpUrl(settings_.url, url)) {  // the address was removed while messages waited
    hooks_.clear();
    return;
  }
  // Built before the connection is opened, so running out of memory leaves no connection behind; the message waits.
  const std::string& item = hooks_.oldest();
  size_t split = item.find('\0');
  if (item.empty() || split == std::string::npos) {  // never so, as queue() makes every message so
    hooks_.takeOldest();
    return;
  }
  const char* body = item.data() + split + 1;
  size_t bodyLen = item.size() - split - 1;
  bool text = item[0] == 't';
  std::string out = "POST " + url.path + " HTTP/1.1\r\nHost: " + url.host + ":" + std::to_string(url.port) +
                    "\r\nContent-Type: " + (text ? "text/plain; charset=utf-8" : JSON_TYPE) + "\r\nContent-Length: " + std::to_string(bodyLen) +
                    "\r\nConnection: close\r\n";
  out.append(item.data() + 1, split - 1);
  out += "\r\n";
  out.reserve(out.size() + bodyLen);
  out.append(body, bodyLen);
  CamPost::Start started = post_.start(url, out, CAM_HOOK_WAIT_MS, CAM_HOOK_WAIT_MS, now);
  if (started == CamPost::NO_SOCKET) return;  // still queued, so it is tried again on the next pass
  if (started == CamPost::REFUSED) {          // kept until its server takes it, or it has had its tries
    hooks_.failed(now);
    hooks_.noteResult("could not connect", chip_->wallTime());
  }
}

std::string CamWebhookSender::pageJson() {
  const CamWebhook& w = settings_;
  bool clockOk = hooks_.resultAt() >= CAM_CLOCK_VALID_AFTER;
  return jsonObject([&](CamJson& j) {
    static const char* const FORMATS[] = {"json", "text", "ntfy", "gotify"};
    j.str("url", w.url).str("format", FORMATS[w.format]).flag("token", !w.token.empty()).flag("alerts", w.alerts).flag("problems", w.problems);
    j.num("daily", w.dailyMinute).num("weekday", w.weeklyDay).num("weekminute", w.weeklyMinute).str("language", w.language);
    j.str("last", hooks_.result()).str("lastAt", clockOk, clockOk ? iso(hooks_.resultAt()) : std::string());
    j.num("waiting", hooks_.count() + !post_.idle()).num("dropped", hooks_.dropped());
    bool tgClock = tg_.resultAt() >= CAM_CLOCK_VALID_AFTER;
    j.object("telegram").flag("token", !w.telegramToken.empty()).str("chat", w.telegramChat);
    j.str("last", tg_.result()).str("lastAt", tgClock, tgClock ? iso(tg_.resultAt()) : std::string());
    j.num("waiting", tg_.count()).num("dropped", tg_.dropped()).str("find", findResult_).array("chats");
    for (const CamTelegramChat& c : chats_) j.object().str("id", c.id).str("name", c.name).end();
    j.end().flag("commands", w.telegramCommands).flag("disarm", w.telegramDisarm).flag("canListen", listen_ != nullptr);
    j.str("listen", listening() ? listenResult_ : std::string()).end();
    // The outside check: whether an address is saved (never the address), how often, and how the last call went.
    const CamCheckIn& k = check_;
    bool kClock = k.lastAt() >= CAM_CLOCK_VALID_AFTER;
    j.object("check").flag("set", k.on()).num("every", w.checkEveryMin).flag("link", link_ != nullptr).str("last", k.result());
    j.str("lastAt", kClock, kClock ? iso(k.lastAt()) : std::string()).flag("ok", k.lastOk()).flag("problem", k.lastProblem());
    j.num("agoS", k.sentAny() && !k.busy(), (long long)((now_ - k.lastMs()) / 1000)).end();
  });
}

// At the set local minute: the nodes, alerts and NVR in one message. Needs the clock; its absence is itself a sign.
// What the hub knows is taken now; the NVR's own log and disk are read next, and the message goes once they are.
void CamWebhookSender::dailyCheck(uint32_t now) {
  const CamWebhook& w = settings_;
  if (!sending() || w.dailyMinute < 0 || chip_->localMinute() != w.dailyMinute) return;
  if (dailySent_ && now - dailySentAt_ < CAM_DAILY_ONCE_MS) return;  // once in the minute it is due
  dailySent_ = true;
  dailySentAt_ = now;
  if (daily_) return;  // the last is still reading the NVR
  time_t t = chip_->wallTime();
  try {
    daily_.reset(new DailyWork());
    DailyWork& work = *daily_;
    work.t = t;
    CamDailyCheck& d = work.d;
    d.hub = cfg_.hostName;
    d.mode = camArmModeName(alarm_.armMode());
    d.nvrListening = events_.nvrListening(now);
    for (int n = 1; n <= CAM_MAX_SENSORS; n++) {
      if (!table_.nodeAt(n).used) continue;
      d.nodes++;
      bool heard = false;
      for (int id = 1; id <= CAM_MAX_SENSORS && !heard; id++)
        heard = table_.slotOf(id).used && table_.slotOf(id).node == n && table_.healthOf(id).heard && now - table_.healthOf(id).heardAt < 86400000u;
      d.heard += heard;
    }
    d.problems = sensorProblems();
    d.allCounted = false;
    for (int n = 0; n < alarm_.log().count(); n++) {
      const CamEvent& e = alarm_.log().recent(n);
      if (e.kind == CAM_EVENT_TEST_ALERT && d.testAgoS < 0 && e.received <= t) d.testAgoS = (long long)(t - e.received);
      if (e.received < t - 86400) {
        d.allCounted = true;  // an older event is kept, so every one of the last day is too
        continue;
      }
      d.alerts += e.kind == CAM_EVENT_REPORT && e.active;
      d.notDelivered += e.kind == CAM_EVENT_NOT_DELIVERED;
    }
    if (alarm_.log().count() < CamEventLog::RECENT) d.allCounted = true;  // nothing has been dropped from memory yet
    chip_->health(work.health);
    d.memoryLow = work.health.lowFree;
    d.stackLeast = work.health.stackLeast;
    uint32_t backupS = 0;
    if (!cfg_.radio || !cfg_.radio->onBackupNetwork(d.backupNetwork, backupS)) d.backupNetwork.clear();
    if (check_.on() && check_.sentAny() && !check_.busy() && !check_.lastOk()) d.outsideFailing = check_.result();
    for (int id : muted(now)) {
      std::string name = table_.slotOf(id).name.empty() ? table_.slotName(id) : table_.slotOf(id).name;
      d.muted.push_back(name + ", " + camDurationText((uint32_t)mutedLeftS(id, now)));
    }
    // The last test as the hub keeps it, too, which outlasts the events kept in memory, so a reminder is not sent early.
    time_t kept = alarm_.lastTestAt();
    if (kept >= CAM_CLOCK_VALID_AFTER && kept <= t && (d.testAgoS < 0 || (long long)(t - kept) < d.testAgoS)) d.testAgoS = (long long)(t - kept);
    // The cameras a photo failed from, every try, since the last daily check: told once, then cleared.
    if (cameras_) {
      for (const CamCameras::PhotoFailure& f : cameras_->photoFailures()) {
        const CamCamera* c = cameras_->find(f.channel);
        std::string name = c ? c->name : camText("channel {0}", {std::to_string(f.channel)});
        d.photosFailed.push_back(
            camCount(f.count, "{0}, {1} time: {2}", "{0}, {1} times: {2}", {name, std::to_string(f.count), camText(f.why.c_str())}));
      }
      cameras_->clearPhotoFailures();
    }
    work.askNvr = nvrWanted() && t >= CAM_CLOCK_VALID_AFTER;
    work.nvr.from = t - 86400;
    work.nvr.to = t;
    work.nvr.since = now;
    if (!work.askNvr) {
      dailyFinish(work);
      daily_.reset();
    }
  } catch (const std::bad_alloc&) {
    daily_.reset();
    droppedForMemory();
  }
}

void CamWebhookSender::dailyStep(uint32_t now) {
  if (!daily_ || !nvrStep(daily_->nvr, now)) return;
  try {
    daily_->d.nvr = camNvrDailyText(nvrReport(daily_->nvr));
    dailyFinish(*daily_);
  } catch (const std::bad_alloc&) {
    droppedForMemory();
  }
  daily_.reset();
}

void CamWebhookSender::dailyFinish(DailyWork& work) {
  const CamDailyCheck& d = work.d;
  const CamHealth& health = work.health;
  time_t t = work.t;
  std::string message = camDailyMessage(d);
  queue("daily check", 2, message, jsonObject([&](CamJson& j) {
          j.str("event", "daily check").str("sensor", "hub").str("name", "").str("time", iso(t)).str("hub", cfg_.hostName);
          j.num("nodes", d.nodes).num("heard", d.heard).array("problems");
          for (const std::string& p : d.problems) j.str(p);
          j.end().num("alerts", d.alerts).flag("allCounted", d.allCounted).num("notDelivered", d.notDelivered);
          j.flag("nvrListening", d.nvrListening).str("mode", d.mode).num("testAgo_s", d.testAgoS >= 0, d.testAgoS);
          j.num("memoryLow_kb", d.memoryLow != 0, d.memoryLow / 1024).num("memoryLowWeb", health.lowWeb).num("memoryLowVideo", health.lowVideo);
          j.num("stackLeast", d.stackLeast != 0, d.stackLeast).str("backupNetwork", !d.backupNetwork.empty(), d.backupNetwork);
          j.array("photosFailed");
          for (const std::string& p : d.photosFailed) j.str(p);
          j.end().str("nvr", !d.nvr.empty(), d.nvr).str("outsideFailing", !d.outsideFailing.empty(), d.outsideFailing);
          j.str("message", message);
        }));
  chip_->healthDayStart();  // told: the next daily check tells the low from here
}

// ---- the NVR's own log and disk, for the daily check and the weekly summary ----

// Only once the cameras were brought in from the NVR, which is when the hub has its login.
bool CamWebhookSender::nvrWanted() const { return cameras_ && !events_.nvrIp().empty() && (!cameras_->list().empty() || cameras_->hubChannel()); }

bool CamWebhookSender::nvrStep(NvrAsk& a, uint32_t now) {
  if (!a.started) {
    if (nvrUser_ && nvrUser_ != &a && cameras_->statsResult() == "looking") {  // the other message's reading
      if (now - a.since < NVR_START_WAIT_MS) return false;
    } else if (cameras_->startNvrStats(events_.nvrIp(), a.from, a.to, now)) {
      a.started = true;
      nvrUser_ = &a;
      a.since = now;
      return false;
    } else if (now - a.since < NVR_START_WAIT_MS) {
      return false;  // a photo or a test under way
    }
    a.why = "the NVR's connection was busy";
    return true;
  }
  const std::string& result = cameras_->statsResult();
  if (result == "looking") {
    if (now - a.since < NVR_READ_WAIT_MS) return false;
    a.why = "the NVR took too long to answer";
  } else {
    a.why = result == "found" ? std::string() : result;
  }
  if (nvrUser_ == &a) nvrUser_ = nullptr;
  return true;
}

CamNvrReport CamWebhookSender::nvrReport(const NvrAsk& a) const {
  CamNvrReport r;
  r.why = a.why;
  if (a.why.empty()) r.stats = &cameras_->nvrStats();
  r.hubChannel = cameras_->hubChannel();
  for (const CamCamera& c : cameras_->list()) r.cameras.push_back(c.channel);
  const CamCameras* cams = cameras_;
  std::string hub = cfg_.hostName;
  int hubChannel = r.hubChannel;
  r.nameOf = [cams, hub, hubChannel](int channel) {
    const CamCamera* c = cams->find(channel);
    if (c && !c->name.empty()) return c->name;
    if (channel == hubChannel) return hub;
    return camText("channel {0}", {std::to_string(channel)});
  };
  return r;
}

// Who a node is in a message: its first sensor's name, or its address.
static std::string nodeLabel(const CamSensorTable& table, int node) {
  for (int id = 1; id <= CAM_MAX_SENSORS; id++)
    if (table.slotOf(id).used && table.slotOf(id).node == node && !table.slotOf(id).name.empty()) return table.slotOf(id).name;
  return camMacText(table.nodeAt(node).mac);
}

// The past week from the history: up to 2000 events, 32 records a pass so the loop is never held long.
bool CamWebhookSender::weeklySummary(uint32_t now, bool force) {
  const CamWebhook& w = settings_;
  if (!sending()) return false;
  if (!force) {
    if (w.weeklyDay < 0 || chip_->localWeekday() != w.weeklyDay || chip_->localMinute() != w.weeklyMinute) return false;
    if (weeklySent_ && now - weeklySentAt_ < CAM_DAILY_ONCE_MS) return false;  // once in the minute it is due
    weeklySent_ = true;
    weeklySentAt_ = now;
  }
  time_t t = chip_->wallTime();
  if (t < CAM_CLOCK_VALID_AFTER) return false;
  if (weekly_) return true;  // one is already under way
  try {
    weekly_.reset(new WeeklyWork());
    weekly_->t = t;
    alarm_.log().scanBegin(weekly_->scan, t - 7 * 86400, 2000);
    return true;
  } catch (const std::bad_alloc&) {
    droppedForMemory();
    return false;
  }
}

void CamWebhookSender::weeklyStep(uint32_t now) {
  if (!weekly_) return;
  static const uint8_t PROBLEMS[] = {
      CAM_EVENT_SILENT,         CAM_EVENT_LOW_BATTERY,  CAM_EVENT_WEAK_SIGNAL,         CAM_EVENT_NOT_DELIVERED,       CAM_EVENT_NVR_GONE,
      CAM_EVENT_NETWORK_LOST,   CAM_EVENT_RESTART_LOOP, CAM_EVENT_NODE_FAULT,          CAM_EVENT_BATTERY_RUNNING_OUT, CAM_EVENT_JAMMING,
      CAM_EVENT_BUSY_SENSOR,    CAM_EVENT_TIME_REFUSED, CAM_EVENT_NODE_UPDATE_STOPPED, CAM_EVENT_NODE_UPDATE_UNDONE,  CAM_EVENT_NODE_ALERTS_LOST,
      CAM_EVENT_SIGNAL_DROPPED, CAM_EVENT_SOLAR_LOW,    CAM_EVENT_NOT_CHARGING};
  WeeklyWork& w = *weekly_;
  if (w.scanned) {  // the history read: now the NVR's, then it goes
    if (w.askNvr && !nvrStep(w.nvr, now)) return;
    try {
      if (w.askNvr) w.s.nvr = camNvrWeeklyText(nvrReport(w.nvr));
      weeklyFinish(w, now);
    } catch (const std::bad_alloc&) {
      droppedForMemory();
    }
    weekly_.reset();
    return;
  }
  try {
    bool over = alarm_.log().scanStep(w.scan, 32, [&](const CamEvent& e) {
      CamWeeklySummary& s = w.s;
      if (e.kind == CAM_EVENT_REPORT && e.active) {
        s.alerts++;
        w.perSensor[e.sensor]++;
        if (!w.names.count(e.sensor)) w.names[e.sensor] = e.text[0] ? std::string(e.text) : std::string(e.sensor);
      }
      s.notDelivered += e.kind == CAM_EVENT_NOT_DELIVERED;
      s.held += e.kind == CAM_EVENT_QUIET_ALERT || e.kind == CAM_EVENT_DISARMED_ALERT || e.kind == CAM_EVENT_HOME_ALERT;
      if (e.kind == CAM_EVENT_TEST_ALERT) {
        s.tests++;
        if (s.testAgoS < 0 && e.received <= w.t) s.testAgoS = (long long)(w.t - e.received);
      }
      for (uint8_t k : PROBLEMS) s.problems += e.kind == k;
    });
    if (over) {
      w.scanned = true;
      w.askNvr = nvrWanted();
      w.nvr.from = w.t - 7 * 86400;
      w.nvr.to = w.t;
      w.nvr.since = now;
      return;
    }
  } catch (const std::bad_alloc&) {  // the summary is given up, counted as a dropped message
    droppedForMemory();
    w.scan.part = 3;
  }
  if (w.scan.part > 2) weekly_.reset();
}

void CamWebhookSender::weeklyFinish(WeeklyWork& w, uint32_t now) {
  CamWeeklySummary& s = w.s;
  s.hub = cfg_.hostName;
  s.mode = camArmModeName(alarm_.armMode());
  s.nvrListening = events_.nvrListening(now);
  s.allCounted = w.scan.complete;
  for (const auto& p : w.perSensor)
    if (p.second > s.busiestAlerts) {
      s.busiestAlerts = p.second;
      s.busiest = w.names[p.first];
    }
  for (int n = 1; n <= CAM_MAX_SENSORS; n++) {
    const CamSensorTable::Node& node = table_.nodeAt(n);
    if (node.used && node.daysLeft >= 0 && node.daysLeft < 30)
      s.batteries.push_back(
          camCount(node.daysLeft, "{0}: about {1} day", "{0}: about {1} days", {nodeLabel(table_, n), std::to_string(node.daysLeft)}));
  }
  s.nowProblems = sensorProblems();
  std::string message = camWeeklyMessage(s);
  queue("weekly summary", 2, message, jsonObject([&](CamJson& j) {
          j.str("event", "weekly summary").str("sensor", "hub").str("name", "").str("time", iso(w.t)).str("hub", cfg_.hostName);
          j.num("alerts", s.alerts).flag("allCounted", s.allCounted).num("notDelivered", s.notDelivered).num("held", s.held);
          j.num("tests", s.tests).num("problems", s.problems).str("busiest", s.busiest).num("busiestAlerts", s.busiestAlerts);
          j.array("batteries");
          for (const std::string& b : s.batteries) j.str(b);
          j.end().array("problemsNow");
          for (const std::string& p : s.nowProblems) j.str(p);
          j.end().flag("nvrListening", s.nvrListening).str("mode", s.mode).num("testAgo_s", s.testAgoS >= 0, s.testAgoS);
          j.str("nvr", !s.nvr.empty(), s.nvr).str("message", message);
        }));
}
