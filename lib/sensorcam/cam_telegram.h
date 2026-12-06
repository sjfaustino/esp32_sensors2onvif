// Notifications through a Telegram bot: what the hub sends to Telegram's Bot API and how it reads the answers. The
// sending itself, over HTTPS, is the board's (CamTelegramLink), on a task of its own, so the hub's loop never waits on it.
#pragma once
#include <stdint.h>
#include <string>
#include <vector>

// A bot's token as @BotFather gives it, "123456789:AAH...": its number, a colon, and 30 to 50 letters, digits, - and _.
bool camTelegramTokenValid(const std::string& token);
// A chat's number, as Telegram gives it: digits, with a - before a group's.
bool camTelegramChatValid(const std::string& chat);

// The path of a Bot API method, such as "sendMessage", with the bot's token in it: never shown or logged.
std::string camTelegramPath(const std::string& token, const char* method);
// sendMessage's body: text (cut to what Telegram takes, at a whole character) to the chat; silent for no sound.
std::string camTelegramMessage(const std::string& chat, const std::string& text, bool silent);
// sendPhoto's body, multipart: the JPEG with its caption, to the chat; boundary: what separates the parts, which
// camTelegramPhotoType names. Telegram takes a caption of 1024 characters; a longer one is cut, at a whole character.
std::string camTelegramPhoto(const std::string& chat, const std::string& caption, const std::string& jpeg, const std::string& boundary);
std::string camTelegramPhotoType(const std::string& boundary);
// getUpdates' body: the latest messages sent to the bot, to find the chat to send to.
std::string camTelegramUpdatesAsk();

// ---- commands: what the saved chat sends the bot (cam_telegram_bot.h) ----

// getUpdates' body for listening: the updates from offset on, Telegram holding the answer up to timeoutS for one to come.
// offset -1 asks for only the latest, so commands sent while the hub was not listening are passed over.
std::string camTelegramListenAsk(long long offset, int timeoutS);
// One update: a message's text, or a button pressed under one of the bot's messages (callback).
struct CamTelegramUpdate {
  long long id = 0;
  std::string chat;       // its chat's number
  std::string chatName;   // the person's name or the group's title, for Find my chat
  bool callback = false;  // a button pressed
  std::string text;       // a message's text, or the button's data
  std::string callbackId;
  long long messageId = 0;  // the message the button is under
  std::string messageText;  // and its text, to add to when changing it
  long long date = 0;       // when the message was sent, or the one with the button; Unix time
};
// The updates in getUpdates' answer, oldest first, and the offset for the next request (past the newest). False when
// it is not that answer.
bool camTelegramUpdates(const std::string& body, std::vector<CamTelegramUpdate>& out, long long& nextOffset);
// A button: what it says and the data it sends back when pressed (up to 64 bytes).
struct CamTelegramButton {
  std::string label, data;
};
// sendMessage's body with rows of buttons under the text.
std::string camTelegramButtons(const std::string& chat, const std::string& text, const std::vector<std::vector<CamTelegramButton>>& rows);
// answerCallbackQuery's body: the press taken, with a short note the app shows a moment; empty for none.
std::string camTelegramAnswer(const std::string& callbackId, const std::string& note);
// editMessageText's body: the message with the buttons given new text, and rows of buttons in place of the old, none
// by default, so they cannot be pressed again.
std::string camTelegramEdit(const std::string& chat, long long messageId, const std::string& text,
                            const std::vector<std::vector<CamTelegramButton>>& rows = {});
// setMyCommands' body: each command and what it does, for the app's / menu.
std::string camTelegramCommandMenu(const std::vector<std::pair<std::string, std::string>>& commands);

// How a request went, from its HTTP status (0: no connection, or no answer) and Telegram's answer.
struct CamTelegramReply {
  enum Outcome { SENT, REFUSED, RETRY };
  Outcome outcome = RETRY;
  uint32_t retryAfterS = 0;  // when Telegram asked to wait, too many having been sent
  std::string result;        // for the page: "sent", or why not, in English (translated where shown)
};
CamTelegramReply camTelegramReply(int status, const std::string& body);

// The chats that wrote to the bot, newest first and each once, from getUpdates' answer. False if it is not one.
struct CamTelegramChat {
  std::string id;
  std::string name;  // the person's name, or the group's title
};
bool camTelegramChats(const std::string& body, std::vector<CamTelegramChat>& out);

// HTTPS to Telegram, by the board: one request at a time, taken by send and answered through result. The outside
// check's calls (cam_checkin.h) go the same way, by fetch, between Telegram's messages.
class CamTelegramLink {
 public:
  virtual ~CamTelegramLink() = default;
  // Starts a POST of body, of that content type, to path at Telegram. False while another is under way.
  virtual bool send(const std::string& path, const std::string& body, const std::string& type) = 0;
  // Starts a GET of a whole http:// or https:// address, given up after timeoutMs. False while another is under way.
  virtual bool fetch(const std::string& url, uint32_t timeoutMs) = 0;
  // True once the request has ended, with its status (0 when it could not connect or had no answer) and answer.
  virtual bool result(int& status, std::string& answer) = 0;
  // A request is under way, so a network socket is in use.
  virtual bool busy() const = 0;
};
