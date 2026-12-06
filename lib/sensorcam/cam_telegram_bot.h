// Commands from Telegram: what the saved chat may ask the hub, and the hub's answers, in the messages' language.
//   /status   how it is: armed or not, the NVR, the nodes, problems, the last alert, the outside check
//   /away     arm away          /home    arm home (from away only with disarming allowed, as it watches less)
//   /disarm   disarm, after a question with buttons: until armed again, 1 h or 8 h; only with disarming allowed
//   /snap     a camera's picture now: buttons for each, or /snap D13
//   /sensors  each sensor and its state           /help, /start   the commands
//   /unmute   a sensor's messages on again: buttons for each muted, or /unmute Gate
// And the buttons under each alert (CamWebhookSender::notify): disarm, which asks as /disarm does; mute that sensor's
// messages for an hour; it was me, noted in the history. They are taken for ALERT_BUTTONS_S.
// Anything from another chat is ignored and not answered, so the bot tells a stranger nothing; so is a command sent more
// than OLD_S before it arrives, as one held up while the hub was off must not act on it later.
#pragma once
#include <stdint.h>
#include <time.h>
#include <functional>
#include <string>
#include <utility>
#include <vector>
#include "cam_alarm.h"
#include "cam_telegram.h"

struct CamBotStatus {
  std::string hub;
  CamArmMode mode = CAM_ARMED_AWAY;
  long long armsAgainS = -1;  // a timed disarm's time left; -1 for none
  bool nvrSet = false, nvrListening = false;
  int nodes = 0, heard = 0;           // the nodes, and those heard from in the last day
  std::vector<std::string> problems;  // as "Gate: silent", translated
  std::string lastAlert;              // the sensor's name; empty for none kept
  long long lastAlertAgoS = -1;
  bool outsideOn = false, outsideOk = false;
  std::string outsideWhy;                                // in English, as the check says it
  std::vector<std::pair<std::string, long long>> muted;  // each sensor whose messages are muted, and the seconds left
};
struct CamBotSensor {
  std::string name;
  const char* state;  // in English: "firing", "quiet", "silent", "low battery", "not heard yet"
};
struct CamBotCamera {
  int channel;
  std::string name;
};
enum CamBotSnap { CAM_SNAP_ASKED, CAM_SNAP_NO_PICTURE, CAM_SNAP_TOO_SOON };

// What the bot needs from the hub. send's kind: 'm' sendMessage, 'a' answerCallbackQuery, 'e' editMessageText.
struct CamBotHooks {
  std::function<CamBotStatus()> status;
  std::function<std::vector<CamBotSensor>()> sensors;
  std::function<std::vector<CamBotCamera>()> cameras;  // those with a picture address
  std::function<CamArmMode()> mode;
  std::function<bool(CamArmMode, uint32_t minutes)> arm;  // from "Telegram"; false when it could not be saved
  std::function<CamBotSnap(int channel)> snap;
  // By the sensor's folder, as "AA-BB-CC-DD-EE-FF/1": each gives its name, or empty for no such sensor, or for unmute
  // one that was not muted.
  std::function<std::string(const std::string& sensor)> mute, unmute, wasYou;
  std::function<std::vector<std::pair<std::string, std::string>>()> muted;  // each muted sensor's folder and name
  std::function<void(char kind, const std::string& body)> send;
};

class CamTelegramBot {
 public:
  static const long long OLD_S = 120;              // a command older than this, by the hub's clock, is passed over
  static const long long QUESTION_S = 300;         // a disarm question's buttons are taken this long
  static const long long ALERT_BUTTONS_S = 86400;  // an alert's buttons, this long
  explicit CamTelegramBot(CamBotHooks hooks) : h_(std::move(hooks)) {}
  // An update from Telegram. chat: the saved chat, the only one obeyed; now: the hub's clock, 0 when not set.
  void handle(const CamTelegramUpdate& u, const std::string& chat, bool disarmAllowed, time_t now);
  // The commands and what each does, for Telegram's / menu, in the messages' language.
  static std::vector<std::pair<std::string, std::string>> menu();
  static std::string statusText(const CamBotStatus& s);  // /status's answer

 private:
  void command(const std::string& name, const std::string& rest, const std::string& chat, bool disarmAllowed);
  void button(const CamTelegramUpdate& u, const std::string& chat, bool disarmAllowed, time_t now);
  void snap(const CamBotCamera& c, const std::string& chat, const CamTelegramUpdate* pressed);
  void disarmQuestion(const std::string& chat);
  void alertButton(const CamTelegramUpdate& u, const std::string& chat, time_t now);
  void unmuteCommand(const std::string& rest, const std::string& chat);
  void say(const std::string& chat, const std::string& text);
  CamBotHooks h_;
};
