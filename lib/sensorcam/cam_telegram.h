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
