#include "cam_telegram.h"
#include "cam_json.h"
#include "cam_json_read.h"

static const size_t TEXT_MOST = 4000;  // Telegram takes 4096 characters; bytes, so a message never passes that

bool camTelegramTokenValid(const std::string& token) {
  size_t colon = token.find(':');
  if (colon == std::string::npos || colon < 1 || colon > 20) return false;
  for (size_t i = 0; i < colon; i++)
    if (token[i] < '0' || token[i] > '9') return false;
  size_t rest = token.size() - colon - 1;
  if (rest < 30 || rest > 50) return false;
  for (size_t i = colon + 1; i < token.size(); i++) {
    char ch = token[i];
    if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '-' || ch == '_')) return false;
  }
  return true;
}

bool camTelegramChatValid(const std::string& chat) {
  size_t start = !chat.empty() && chat[0] == '-' ? 1 : 0;
  if (chat.size() == start || chat.size() - start > 20) return false;
  for (size_t i = start; i < chat.size(); i++)
    if (chat[i] < '0' || chat[i] > '9') return false;
  return true;
}

std::string camTelegramPath(const std::string& token, const char* method) { return "/bot" + token + "/" + method; }

// A whole UTF-8 text no longer than most bytes.
static std::string cut(const std::string& text, size_t most) {
  size_t n = text.size() < most ? text.size() : most;
  while (n < text.size() && n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80) n--;
  return text.substr(0, n);
}

std::string camTelegramMessage(const std::string& chat, const std::string& text, bool silent) {
  std::string out;
  CamJson(out).object().str("chat_id", chat).str("text", cut(text, TEXT_MOST)).flag("disable_notification", silent).end().finish();
  return out;
}

std::string camTelegramPhoto(const std::string& chat, const std::string& caption, const std::string& jpeg, const std::string& boundary) {
  auto field = [&](const char* name, const std::string& value) {
    return "--" + boundary + "\r\nContent-Disposition: form-data; name=\"" + name + "\"\r\n\r\n" + value + "\r\n";
  };
  std::string out = field("chat_id", chat) + field("caption", cut(caption, 1000));
  out += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"photo\"; filename=\"alert.jpg\"\r\nContent-Type: image/jpeg\r\n\r\n";
  out.reserve(out.size() + jpeg.size() + boundary.size() + 8);
  out += jpeg;
  out += "\r\n--" + boundary + "--\r\n";
  return out;
}

std::string camTelegramPhotoType(const std::string& boundary) { return "multipart/form-data; boundary=" + boundary; }

std::string camTelegramUpdatesAsk() {
  std::string out;
  CamJson j(out);
  j.object().num("limit", 20).num("timeout", 0).array("allowed_updates").str("message").str("channel_post").str("my_chat_member").end();
  j.end().finish();
  return out;
}

std::string camTelegramListenAsk(long long offset, int timeoutS) {
  std::string out;
  CamJson j(out);
  j.object().num("offset", offset).num("limit", 20).num("timeout", timeoutS);
  j.array("allowed_updates").str("message").str("callback_query").str("my_chat_member").end();
  j.end().finish();
  return out;
}

static std::string chatName(const CamJsonValue& chat) {
  std::string name = chat.get("title").text;
  if (name.empty()) name = chat.get("first_name").text + (chat.get("last_name").text.empty() ? "" : " " + chat.get("last_name").text);
  if (!chat.get("username").text.empty()) name += (name.empty() ? "@" : " (@") + chat.get("username").text + (name.empty() ? "" : ")");
  return name;
}

bool camTelegramUpdates(const std::string& body, std::vector<CamTelegramUpdate>& out, long long& nextOffset) {
  out.clear();
  CamJsonValue v;
  if (!camJsonParse(body, v) || !v.get("ok").flag || v.get("result").type != CamJsonValue::LIST) return false;
  for (const CamJsonValue& u : v.get("result").items) {
    if (u.get("update_id").type != CamJsonValue::NUMBER) continue;
    long long id = u.get("update_id").number;
    if (id + 1 > nextOffset) nextOffset = id + 1;
    CamTelegramUpdate x;
    x.id = id;
    const CamJsonValue* message = nullptr;
    if (u.get("callback_query").type == CamJsonValue::OBJECT) {
      const CamJsonValue& q = u.get("callback_query");
      x.callback = true;
      x.callbackId = q.get("id").text;
      x.text = q.get("data").text;
      message = &q.get("message");
      x.messageText = message->get("text").text;
    } else {
      for (const char* kind : {"message", "my_chat_member"})
        if (u.get(kind).type == CamJsonValue::OBJECT) message = &u.get(kind);
      if (message) x.text = message->get("text").text;
    }
    if (!message || message->get("chat").get("id").type != CamJsonValue::NUMBER) continue;
    x.chat = std::to_string(message->get("chat").get("id").number);
    x.chatName = chatName(message->get("chat"));
    x.messageId = message->get("message_id").number;
    x.date = message->get("date").number;
    out.push_back(x);
  }
  return true;
}

std::string camTelegramButtons(const std::string& chat, const std::string& text, const std::vector<std::vector<CamTelegramButton>>& rows) {
  std::string out;
  CamJson j(out);
  j.object().str("chat_id", chat).str("text", cut(text, TEXT_MOST)).object("reply_markup").array("inline_keyboard");
  for (const auto& row : rows) {
    j.array();
    for (const CamTelegramButton& b : row) j.object().str("text", b.label).str("callback_data", b.data.substr(0, 64)).end();
    j.end();
  }
  j.end().end().end().finish();
  return out;
}

std::string camTelegramAnswer(const std::string& callbackId, const std::string& note) {
  std::string out;
  CamJson j(out);
  j.object().str("callback_query_id", callbackId);
  if (!note.empty()) j.str("text", cut(note, 190));
  j.end().finish();
  return out;
}

static void keyboard(CamJson& j, const std::vector<std::vector<CamTelegramButton>>& rows) {
  j.object("reply_markup").array("inline_keyboard");
  for (const auto& row : rows) {
    j.array();
    for (const CamTelegramButton& b : row) j.object().str("text", b.label).str("callback_data", b.data.substr(0, 64)).end();
    j.end();
  }
  j.end().end();
}

std::string camTelegramEdit(const std::string& chat, long long messageId, const std::string& text,
                            const std::vector<std::vector<CamTelegramButton>>& rows) {
  std::string out;
  CamJson j(out);
  j.object().str("chat_id", chat).num("message_id", messageId).str("text", cut(text, TEXT_MOST));
  if (!rows.empty()) keyboard(j, rows);
  j.end().finish();
  return out;
}

std::string camTelegramCommandMenu(const std::vector<std::pair<std::string, std::string>>& commands) {
  std::string out;
  CamJson j(out);
  j.object().array("commands");
  for (const auto& c : commands) j.object().str("command", c.first).str("description", cut(c.second, 250)).end();
  j.end().end().finish();
  return out;
}

CamTelegramReply camTelegramReply(int status, const std::string& body) {
  CamTelegramReply r;
  CamJsonValue v;
  bool read = camJsonParse(body, v) && v.type == CamJsonValue::OBJECT;
  if (status == 0) {
    r.result = "could not reach Telegram";
  } else if (status == 200 && read && v.get("ok").flag) {
    r.outcome = CamTelegramReply::SENT;
    r.result = "sent";
  } else if (status == 429) {  // sent again once the wait it gave is over
    long long after = v.get("parameters").get("retry_after").number;
    r.retryAfterS = after > 0 && after < 3600 ? (uint32_t)after : 30;
    r.result = "Telegram asked to wait, as too many were sent";
  } else if (status >= 500 || status == 200) {  // Telegram's own trouble, or an answer that could not be read
    r.result = "Telegram did not take it; it is sent again";
  } else {  // refused for what it is: sent again, it would be refused again and hold back the rest
    r.outcome = CamTelegramReply::REFUSED;
    if (status == 401 || status == 404)
      r.result = "Telegram refused the bot's token";
    else if (v.get("description").text.find("chat not found") != std::string::npos)
      r.result = "Telegram does not know that chat: send the bot a message, then find your chat again";
    else if (status == 403)
      r.result = "the bot may not write to that chat: start a chat with it, or unblock it";
    else
      r.result = "Telegram refused the message";
  }
  return r;
}

bool camTelegramChats(const std::string& body, std::vector<CamTelegramChat>& out) {
  out.clear();
  CamJsonValue v;
  if (!camJsonParse(body, v) || !v.get("ok").flag || v.get("result").type != CamJsonValue::LIST) return false;
  const std::vector<CamJsonValue>& updates = v.get("result").items;
  for (size_t i = updates.size(); i-- > 0;) {
    const CamJsonValue* chat = nullptr;
    for (const char* kind : {"message", "edited_message", "channel_post", "my_chat_member"})
      if (updates[i].get(kind).get("chat").type == CamJsonValue::OBJECT) chat = &updates[i].get(kind).get("chat");
    if (!chat || chat->get("id").type != CamJsonValue::NUMBER) continue;
    std::string id = std::to_string(chat->get("id").number);
    bool seen = false;
    for (const CamTelegramChat& c : out) seen = seen || c.id == id;
    if (seen) continue;
    out.push_back({id, chatName(*chat)});
  }
  return true;
}
