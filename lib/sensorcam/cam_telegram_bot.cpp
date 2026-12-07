#include "cam_telegram_bot.h"
#include <ctype.h>
#include <stdlib.h>
#include "cam_events.h"
#include "cam_text.h"

static std::string lower(std::string s) {
  for (char& ch : s) ch = (char)tolower((unsigned char)ch);
  return s;
}

std::vector<std::pair<std::string, std::string>> CamTelegramBot::menu() {
  return {{"status", camText("How the hub is: armed, the NVR, problems")},
          {"away", camText("Arm away")},
          {"home", camText("Arm home")},
          {"disarm", camText("Disarm, once you confirm")},
          {"snap", camText("A picture from a camera, now")},
          {"sensors", camText("Each sensor and its state")},
          {"unmute", camText("A muted sensor's messages on again")},
          {"help", camText("The commands")}};
}

std::string CamTelegramBot::statusText(const CamBotStatus& s) {
  std::string m = "🛡 " + camText("The hub {0}", {s.hub}) + "\n";
  if (s.mode == CAM_ARMED_AWAY)
    m += "🔒 " + std::string(camText("Armed away"));
  else if (s.mode == CAM_ARMED_HOME)
    m += "🏠 " + std::string(camText("Armed home"));
  else
    m += "🔓 " +
         (s.armsAgainS > 0 ? camText("Disarmed, arming again in {0}", {camDurationText((uint32_t)s.armsAgainS)}) : std::string(camText("Disarmed")));
  m += "\n" + std::string(!s.nvrSet        ? "⚠️ " + std::string(camText("No NVR address set: alerts are not recorded"))
                          : s.nvrListening ? "✅ " + std::string(camText("The NVR is listening"))
                                           : "⚠️ " + std::string(camText("The NVR is not listening: alerts are not recorded")));
  m += "\n" + camText("Nodes: {0} of {1} heard in the last day", {std::to_string(s.heard), std::to_string(s.nodes)});
  m += "\n" + (s.lastAlert.empty()
                   ? std::string(camText("No alert in the history yet"))
                   : camText("Last alert: {0}, {1} ago", {s.lastAlert, camDurationText((uint32_t)(s.lastAlertAgoS < 0 ? 0 : s.lastAlertAgoS))}));
  if (s.outsideOn)
    m += "\n" + (s.outsideOk ? "✅ " + std::string(camText("Outside check: getting through"))
                             : "⚠️ " + camText("Outside check: {0}", {camCheckResultText(s.outsideWhy)}));
  for (const auto& x : s.muted) m += "\n🔕 " + camText("{0}: messages muted, {1} more", {x.first, camDurationText((uint32_t)x.second)});
  if (s.problems.empty()) {
    m += "\n\n" + std::string(camText("No problems with the sensors."));
  } else {
    m += "\n\n" + std::string(camText("Problems:"));
    for (const std::string& p : s.problems) m += "\n• " + p;
  }
  return m;
}

void CamTelegramBot::say(const std::string& chat, const std::string& text) { h_.send('m', camTelegramMessage(chat, text, false)); }

void CamTelegramBot::handle(const CamTelegramUpdate& u, const std::string& chat, bool disarmAllowed, time_t now) {
  if (chat.empty() || u.chat != chat) return;  // a stranger is told nothing
  if (u.callback) {
    button(u, chat, disarmAllowed, now);
    return;
  }
  bool clockOk = now >= CAM_CLOCK_VALID_AFTER;
  if (clockOk && u.date > 0 && now - (time_t)u.date > OLD_S) return;  // held up while the hub was off: not acted on now
  const std::string& t = u.text;
  if (t.empty()) return;
  if (t[0] != '/') {
    say(chat, camText("Send /help for the commands."));
    return;
  }
  size_t space = t.find(' ');
  std::string name = lower(t.substr(1, space == std::string::npos ? std::string::npos : space - 1));
  size_t at = name.find('@');  // "/snap@my_hub_bot", as a group writes it
  if (at != std::string::npos) name.resize(at);
  std::string rest = space == std::string::npos ? std::string() : t.substr(space + 1);
  while (!rest.empty() && rest.back() == ' ') rest.pop_back();
  command(name, rest, chat, disarmAllowed);
}

void CamTelegramBot::command(const std::string& name, const std::string& rest, const std::string& chat, bool disarmAllowed) {
  if (name == "start" || name == "help") {
    std::string m = camText("The commands:");
    for (const auto& c : menu()) m += "\n/" + c.first + " — " + c.second;
    if (!disarmAllowed)
      m += "\n\n" + std::string(camText("Disarming from Telegram is off: turn it on under Notifications, Telegram, on the hub's page."));
    say(chat, m);
  } else if (name == "status") {
    say(chat, statusText(h_.status()));
  } else if (name == "away") {
    say(chat, h_.arm(CAM_ARMED_AWAY, 0) ? "✅ " + std::string(camText("Armed away."))
                                        : "⚠️ " + std::string(camText("The change could not be saved; try again.")));
  } else if (name == "home") {
    if (h_.mode() == CAM_ARMED_AWAY && !disarmAllowed) {  // watches less than away: as a disarm
      say(chat, camText("Arming home watches less than away, so it needs disarming from Telegram turned on, under Notifications, Telegram, "
                        "on the hub's page."));
      return;
    }
    say(chat, h_.arm(CAM_ARMED_HOME, 0) ? "✅ " + std::string(camText("Armed home."))
                                        : "⚠️ " + std::string(camText("The change could not be saved; try again.")));
  } else if (name == "disarm") {
    if (!disarmAllowed) {
      say(chat, camText("Disarming from Telegram is off: turn it on under Notifications, Telegram, on the hub's page."));
      return;
    }
    disarmQuestion(chat);
  } else if (name == "snap") {
    std::vector<CamBotCamera> all = h_.cameras(), matches;
    std::string want = lower(rest);
    for (const CamBotCamera& c : all) {
      std::string n = lower(c.name);
      if (want.empty() || n == want || n.compare(0, want.size(), want) == 0) matches.push_back(c);
    }
    for (const CamBotCamera& c : matches)  // a whole name chosen is that one, though others start with it
      if (!want.empty() && lower(c.name) == want) matches = {c};
    if (all.empty()) {
      say(chat, camText("No camera has a picture yet: bring the cameras in and test them on the hub's NVR page."));
    } else if (matches.size() == 1 && !want.empty()) {
      snap(matches[0], chat, nullptr);
    } else if (matches.empty()) {
      say(chat, camText("No camera is called {0}. Send /snap to choose one.", {rest}));
    } else {
      std::vector<std::vector<CamTelegramButton>> rows;
      for (size_t i = 0; i < matches.size(); i++) {
        if (i % 2 == 0) rows.emplace_back();
        rows.back().push_back({matches[i].name, "s" + std::to_string(matches[i].channel)});
      }
      h_.send('m', camTelegramButtons(chat, camText("Which camera?"), rows));
    }
  } else if (name == "unmute") {
    unmuteCommand(rest, chat);
  } else if (name == "sensors") {
    std::vector<CamBotSensor> all = h_.sensors();
    std::string m = all.empty() ? std::string(camText("No sensors yet.")) : std::string(camText("The sensors:"));
    for (const CamBotSensor& s : all) m += "\n• " + s.name + ": " + camText(s.state);
    say(chat, m);
  } else {
    say(chat, camText("There is no command /{0}. Send /help for the commands.", {name}));
  }
}

void CamTelegramBot::disarmQuestion(const std::string& chat) {
  h_.send('m', camTelegramButtons(
                   chat, camText("Disarm the hub? Alerts are then only logged, not recorded."),
                   {{{camText("Until armed again"), "d0"}, {camText("For 1 h"), "d60"}, {camText("For 8 h"), "d480"}}, {{camText("Cancel"), "dx"}}}));
}

void CamTelegramBot::unmuteCommand(const std::string& rest, const std::string& chat) {
  std::vector<std::pair<std::string, std::string>> all = h_.muted(), matches;
  std::string want = lower(rest);
  for (const auto& m : all)
    if (want.empty() || lower(m.second).compare(0, want.size(), want) == 0) matches.push_back(m);
  if (all.empty()) {
    say(chat, camText("No sensor's messages are muted."));
  } else if (matches.size() == 1) {
    std::string name = h_.unmute(matches[0].first);
    say(chat, "🔔 " + camText("{0}'s messages are on again.", {name.empty() ? matches[0].second : name}));
  } else if (matches.empty()) {
    say(chat, camText("No muted sensor is called {0}. Send /unmute to choose one.", {rest}));
  } else {
    std::vector<std::vector<CamTelegramButton>> rows;
    for (const auto& m : matches) rows.push_back({{m.second, "u:" + m.first}});
    h_.send('m', camTelegramButtons(chat, camText("Which sensor's messages?"), rows));
  }
}

// The buttons under an alert, and Unmute after a mute: "dq" asks to disarm, "m:", "u:" and "y:" with the sensor's
// folder mute it, unmute it and say it was you. The message changes to say what was done, without the old buttons.
void CamTelegramBot::alertButton(const CamTelegramUpdate& u, const std::string& chat, time_t now) {
  const std::string& d = u.text;
  std::string sensor = d.size() > 2 ? d.substr(2) : std::string();
  bool clockOk = now >= CAM_CLOCK_VALID_AFTER;
  if (d[0] != 'u' && clockOk && u.date > 0 && now - (time_t)u.date > ALERT_BUTTONS_S) {
    h_.send('a', camTelegramAnswer(u.callbackId, camText("This alert is too old for its buttons.")));
    return;
  }
  std::string name = d[0] == 'm' ? h_.mute(sensor) : d[0] == 'u' ? h_.unmute(sensor) : h_.wasYou(sensor);
  if (name.empty()) {
    h_.send('a', camTelegramAnswer(u.callbackId, d[0] == 'u' ? camText("Its messages were not muted.") : camText("That sensor is gone.")));
    if (d[0] == 'u') h_.send('e', camTelegramEdit(chat, u.messageId, u.messageText));  // its Unmute button gone
    return;
  }
  h_.send('a', camTelegramAnswer(u.callbackId, ""));
  if (d[0] == 'm')
    h_.send('e', camTelegramEdit(chat, u.messageId,
                                 u.messageText + "\n\n🔕 " + camText("{0}'s messages muted for 1 h. The NVR still records its alerts.", {name}),
                                 {{{camText("Unmute"), "u:" + sensor}}}));
  else if (d[0] == 'u')
    h_.send('e', camTelegramEdit(chat, u.messageId, u.messageText + "\n🔔 " + camText("{0}'s messages are on again.", {name})));
  else
    h_.send('e', camTelegramEdit(chat, u.messageId, u.messageText + "\n\n✅ " + camText("Noted in the history: it was you.")));
}

void CamTelegramBot::snap(const CamBotCamera& c, const std::string& chat, const CamTelegramUpdate* pressed) {
  CamBotSnap r = h_.snap(c.channel);
  std::string m = r == CAM_SNAP_ASKED      ? "📷 " + camText("Asking {0} for a picture…", {c.name})
                  : r == CAM_SNAP_TOO_SOON ? camText("{0} sent a picture moments ago; try again in a few seconds.", {c.name})
                                           : camText("{0} has no picture address: test it on the hub's NVR page.", {c.name});
  if (pressed) {
    h_.send('a', camTelegramAnswer(pressed->callbackId, ""));
    h_.send('e', camTelegramEdit(chat, pressed->messageId, m));
  } else {
    say(chat, m);
  }
}

void CamTelegramBot::button(const CamTelegramUpdate& u, const std::string& chat, bool disarmAllowed, time_t now) {
  const std::string& d = u.text;
  bool clockOk = now >= CAM_CLOCK_VALID_AFTER;
  if (!d.empty() && d[0] == 's') {
    int channel = (int)strtol(d.c_str() + 1, nullptr, 10);
    for (const CamBotCamera& c : h_.cameras())
      if (c.channel == channel) {
        snap(c, chat, &u);
        return;
      }
    h_.send('a', camTelegramAnswer(u.callbackId, camText("That camera is gone.")));
    return;
  }
  if (d.size() > 2 && (d[0] == 'm' || d[0] == 'u' || d[0] == 'y') && d[1] == ':') {
    alertButton(u, chat, now);
    return;
  }
  if (d == "dq") {  // an alert's Disarm: asks, as /disarm does
    h_.send('a', camTelegramAnswer(u.callbackId, disarmAllowed ? std::string() : camText("Disarming from Telegram is off.")));
    if (disarmAllowed) disarmQuestion(chat);
    return;
  }
  if (d.empty() || d[0] != 'd') {
    h_.send('a', camTelegramAnswer(u.callbackId, ""));
    return;
  }
  std::string m;
  if (d == "dx") {
    m = camText("Not disarmed.");
  } else if (clockOk && u.date > 0 && now - (time_t)u.date > QUESTION_S) {
    m = camText("This question is too old: send /disarm again.");
  } else if (!disarmAllowed) {
    m = camText("Disarming from Telegram is off: turn it on under Notifications, Telegram, on the hub's page.");
  } else {
    uint32_t minutes = (uint32_t)strtol(d.c_str() + 1, nullptr, 10);
    if (!h_.arm(CAM_DISARMED, minutes))
      m = "⚠️ " + std::string(camText("The change could not be saved; try again."));
    else
      m = "✅ " + (minutes ? camText("Disarmed for {0}.", {minutes % 60 ? camDurationText(minutes * 60) : std::to_string(minutes / 60) + " h"})
                           : std::string(camText("Disarmed until armed again.")));
  }
  h_.send('a', camTelegramAnswer(u.callbackId, ""));
  h_.send('e', camTelegramEdit(chat, u.messageId, m));
}
