// What the board gives the hub: its settings at the start, and the chip, radio and storage parts it works through.
#pragma once
#include <stdint.h>
#include <time.h>
#include <string>
#include "cam_json.h"
#include "cam_soap.h"
#include "cam_telegram.h"

// Every setting kept in flash and in a backup, in one table: key, kind and valid range (a number within min and max, a
// text when check passes). The pages' and the backup's checks come from here; tools/check_settings.py checks that
// hub_settings.cpp loads and saves each one.
enum CamSettingKind : char { CAM_KIND_TEXT = 's', CAM_KIND_PORT = 'u', CAM_KIND_INT = 'i', CAM_KIND_FLAG = 'b' };
struct CamSetting {
  const char* space;
  const char* key;
  CamSettingKind kind;
  long long min, max;
  bool (*check)(const std::string& value);
};
extern const CamSetting CAM_SETTINGS[];
extern const size_t CAM_SETTING_COUNT;
const CamSetting* camSetting(const std::string& key);  // key is "space.key", such as "net.web"; nullptr for none
// Whether a value, as text, is good for that setting. False for an unknown key.
bool camSettingValid(const std::string& key, const std::string& value);
// The same for a number, read into out when it is good.
bool camSettingNumber(const std::string& key, const std::string& value, long long& out);
bool camBackupValueValid(const std::string& key, const std::string& value);  // camSettingValid, for the backup
bool camBackupValueKept(const std::string& key, const std::string& value);   // false for a valid value restore leaves alone
// The table, to go through with a for loop.
struct CamSettingList {
  const CamSetting* begin() const { return CAM_SETTINGS; }
  const CamSetting* end() const { return CAM_SETTINGS + CAM_SETTING_COUNT; }
};
inline CamSettingList camSettings() { return {}; }

const uint32_t CAM_MAX_DISARM_MINUTES = 7 * 1440;
// A timed disarm after a restart: until is its end (UTC seconds), 1 when it began without a clock. Over once passed, or at
// once when the time left cannot be known (no clock then, or none within startWaitMs of the start).
bool camTimedDisarmOver(int64_t until, time_t wallNow, uint32_t msSinceStart, uint32_t startWaitMs);
std::string camMinutesText(uint32_t minutes);  // "30 min", "2 h", "1 day"

// Copies text into a fixed buffer, shortened if needed without splitting a UTF-8 character.
void camCopyText(char* out, size_t size, const char* text);  // without using the heap

struct CamSettings {
  uint16_t onvifPort = 0;
  uint16_t webPort = 0;
  uint16_t rtspPort = 0;
  std::string name;  // empty keeps the current name
  bool passwordOn = false;
  std::string password;     // empty keeps the current password while protection stays on
  bool hostsGiven = false;  // otherwise the other names are kept
  std::string hosts;        // other names the web port answers to, comma-separated
  // A port or the name changed, so the hub restarts; a new password or other names apply at once.
  bool restart = false;
};

struct CamTime {
  bool ntp = true;
  std::string server;     // empty keeps the current NTP server
  int offsetMinutes = 0;  // east of UTC. Only display and the scheduled restart use it; the NVR always gets UTC.
  int dst = 0;            // 0 none, 1 Europe, 2 United States
  long long epoch = 0;    // manual mode: the time to set, or 0 to leave the clock alone
};

// The status LEDs' pins, -1 for none. lowOn: lit when the pin is low. rgb: one WS2812 RGB LED. See cam_status_leds.h.
struct CamLedPins {
  int green = -1, red = -1, rgb = -1;
  bool lowOn = false;
};

struct CamSchedule {
  bool on = false;
  int day = -1;    // -1 every day, otherwise 0 is Sunday
  int minute = 0;  // minutes after midnight, local time
};

// JSON (Home Assistant, Node-RED), plain text, or ntfy / Gotify with a title and priority.
enum CamHookFormat : int { CAM_HOOK_JSON = 0, CAM_HOOK_TEXT = 1, CAM_HOOK_NTFY = 2, CAM_HOOK_GOTIFY = 3 };

// Messages to a web address of the user's choosing, such as Home Assistant, Node-RED, ntfy or Gotify.
struct CamWebhook {
  std::string url;              // http:// with an IPv4 address; empty sends nothing
  int format = CAM_HOOK_JSON;   // a CamHookFormat
  std::string token;            // ntfy's access token, or Gotify's application token; empty for none
  bool alerts = true;           // sensor alerts
  bool problems = true;         // silent nodes, low batteries and weak signals
  int dailyMinute = -1;         // the daily check, in minutes after local midnight; -1 sends none
  int weeklyDay = -1;           // the weekly summary's day, 0 for Sunday to 6; -1 sends none
  int weeklyMinute = 9 * 60;    // and its time, in minutes after local midnight
  std::string language = "en";  // of the messages: "en", or a language the build put in (cam_text.h)
  // A Telegram bot, the other place the same messages go (cam_telegram.h): its token, never shown, and the chat. Either
  // empty sends nothing there.
  std::string telegramToken;
  std::string telegramChat;
  // The outside check (cam_checkin.h): a check-in service's address, never shown, as it lets anyone report for the hub;
  // empty for none. And how often, in minutes.
  std::string checkUrl;
  int checkEveryMin = 5;
  // Commands from the saved chat (cam_telegram_bot.h), off until chosen; disarming by them, and arming home from away,
  // only with telegramDisarm as well.
  bool telegramCommands = false;
  bool telegramDisarm = false;
  // Where the hub is, as "37.0194,-7.9304", for the sunshine forecast of nodes on solar power (cam_solar.h); empty for
  // none. Read from Open-Meteo by Telegram's link, as the outside check is.
  std::string place;
};

// An MQTT broker, through which Home Assistant finds the hub and its sensors by itself.
struct CamMqtt {
  std::string host;  // the broker's IPv4 address; empty turns MQTT off
  uint16_t port = 1883;
  std::string user;  // empty logs in without a user name or password
  std::string password;
};

// The hub's health, for Home Assistant's diagnostic sensors. Bytes, except where it says otherwise.
struct CamHealth {
  uint32_t freeHeap = 0;
  uint32_t lowestFreeHeap = 0;     // since the start
  uint32_t largestBlock = 0;       // what one allocation can have now
  uint32_t worstLargestBlock = 0;  // the least that has been, since the start: how cut up the memory has got
  uint32_t espNowDropped = 0;      // arrived while the hub was busy, as their senders resend, or too long for it to read
  int wifiRssi = 0;                // dBm; 0 when not connected
  uint64_t uptimeS = 0;
  // The least free memory since the last daily check or the start, when (0 without a clock), and the web and video
  // connections open then. 0 when this build does not keep it.
  uint32_t lowFree = 0;
  int64_t lowAt = 0;
  uint16_t lowWeb = 0, lowVideo = 0;
  // The least free main-loop stack since the start; 0 when unknown (the PC build's stack says nothing of the board's).
  uint32_t stackLeast = 0;
};

enum CamArmMode : uint8_t { CAM_DISARMED, CAM_ARMED_AWAY, CAM_ARMED_HOME };
const char* camArmModeName(CamArmMode mode);  // "disarmed", "away" or "home", as the API gives it

// How often memory ran out and only that piece of work was dropped. One count the server owns and every part adds to.
class CamMemoryFailures {
 public:
  void note() { count_++; }
  uint32_t count() const { return count_; }

 private:
  uint32_t count_ = 0;
};

struct CamAddress {
  bool dhcp = true;
  std::string ip, mask, gateway, dns;  // already validated; dns may be empty, meaning the gateway
};

// The joined network: IPv4 address and mask (inet_addr order), its name, and the network a fixed address is saved for.
struct CamJoined {
  uint32_t ip = 0, mask = 0;
  std::string network, fixedFor;
};

// What the board does for the hub, in three parts. Each default is a board without the feature, so a PC build or a test
// overrides only what it uses, and a part left out of CamConfig has every default.

// The chip: memory, storage, firmware updates, the crash report, restarts, the clock and Device Info.
class CamChip {
 public:
  virtual ~CamChip() = default;
  virtual bool storageUsage(uint32_t& used, uint32_t& total) { return false; }  // false: not known, and nothing is limited by it
  virtual bool canAllocate(size_t bytes) { return true; }                       // lets large requests be refused before they exhaust RAM
  virtual bool hasHeadroom() { return true; }                                   // whether new connections and video frames are safe right now
  // A new firmware still proving itself: an update now would write over the one it would go back to.
  virtual bool firmwareOnTrial() { return false; }
  virtual bool firmwareBegin(size_t size) { return false; }
  virtual bool firmwareWrite(const uint8_t* data, size_t len) { return false; }
  virtual bool firmwareEnd(bool commit) { return false; }  // commit restarts the hub shortly after the reply
  virtual size_t crashSize() { return 0; }                 // bytes of the crash report the chip saved to flash; 0 when there is none
  virtual bool crashRead(size_t offset, char* out, size_t len) { return false; }
  virtual bool crashDelete() { return false; }
  virtual bool maintenance(const std::string& action) { return false; }  // "reboot", "reset" or "newkeys"; restarts shortly after replying
  virtual void deviceRows(CamJson& j) {}                                 // ["label","value"] arrays for the Device Info page
  virtual bool random32(uint32_t& out) { return false; }                 // a number from the chip's random source; false where there is none
  virtual bool tellsHealth() { return false; }                           // health() has figures, for Home Assistant's diagnostic sensors
  virtual void health(CamHealth& h) {}
  virtual void healthDayStart() {}  // the daily check has told the day's low: a new day's starts
  // The heap's own low-water mark since the last call, so brief falls show too; 0 where the board does not keep it.
  virtual uint32_t takeMemoryLow() { return 0; }
  virtual time_t wallTime() { return time(nullptr); }  // seconds since 1970 UTC; before the clock is set, a small number
  virtual int localMinute() { return -1; }             // minutes after local midnight, or -1 when the clock is not set; for quiet hours
  virtual int localWeekday() { return -1; }            // 0 for Sunday to 6, or -1 when the clock is not set
  virtual void timeInfo(CamJson& j) {}                 // the Time page's members
  virtual bool timeSave(const CamTime& t) { return false; }
};

// The radio: Wi-Fi and its setup network, the hub's address, and ESP-NOW.
class CamRadio {
 public:
  virtual ~CamRadio() = default;
  virtual bool setupActive() { return false; }  // the setup network is open
  virtual void wifiNetworks(CamJson& j) {}      // the setup page's members: name, current, backup, scanning, networks
  virtual bool wifiSave(const std::string& ssid, const std::string& password, bool backup) { return false; }
  virtual void addressInfo(CamJson& j) {}                                      // the Network page's members
  virtual bool addressSave(const CamAddress& a) { return false; }              // stores DHCP or a fixed address; applies after a restart
  virtual void onvifNetwork(SoapContext& s) {}                                 // fills in the hub's network details for ONVIF clients
  virtual void espNowInfo(CamJson& j) { j.str("mac", "").num("channel", 0); }  // the Nodes and pairing page's: the hub's mac and channel
  virtual int wifiChannel() { return 0; }                                      // told to nodes in the pairing answer
  // On the backup Wi-Fi network: its name, and how many seconds since it was joined. False on the main one.
  virtual bool onBackupNetwork(std::string& name, uint32_t& forS) { return false; }
  virtual bool joined(CamJoined& j) { return false; }  // false off the network
  virtual bool hasEspNow() { return false; }
  // To a sensor node, from the task that calls poll().
  virtual void espNowSend(const uint8_t mac[6], const uint8_t* data, int len) {}
  // The same, in the usual mode even to a node answered in Long Range, which it may no longer hear.
  virtual void espNowSendUsual(const uint8_t mac[6], const uint8_t* data, int len) { espNowSend(mac, data, len); }
  // Adds ESP-NOW Long Range beside the usual modes. The first call drops Wi-Fi for a moment; later ones do nothing.
  virtual void allowLongRange() {}
  // Whether everything to this node goes in Long Range, as it says it sends.
  virtual void espNowLongRange(const uint8_t mac[6], bool on) {}
  // The Long Range radio test, /api/radio-test. Start false when running already or off the network.
  virtual bool hasRadioTest() { return false; }
  virtual bool radioTest(bool start, CamJson& j) { return false; }
};

// Where settings are kept, so they last through a restart. Each is false when they could not be kept.
class CamStore {
 public:
  virtual ~CamStore() = default;
  virtual bool settingsSave(const CamSettings& s) { return false; }         // new settings; they apply after a restart
  virtual bool passwordSave(const std::string& password) { return false; }  // a blank hub's first password; it applies after a restart
  virtual bool healthSave(bool alarm) { return false; }
  virtual std::string backupText() { return std::string(); }
  virtual bool restoreText(const std::string& text) { return false; }
  virtual bool scheduleSave(const CamSchedule& s) { return false; }
  virtual bool webhookSave(const CamWebhook& w) { return false; }
  virtual bool armedSave(CamArmMode mode, int64_t until) { return false; }
  virtual bool rearmSave(uint32_t minutes) { return false; }
  virtual bool backupNoted(int64_t at, int paired) { return false; }  // a sealed backup was made
  virtual bool recordingConfirmed(int64_t at) { return false; }       // someone found a test alert's recording on the NVR
  virtual bool videoLossSave(bool set) { return false; }              // the NVR alarms when the hub's channel loses video
  virtual bool mqttSave(const CamMqtt& m) { return false; }
  virtual bool nvrSave(const std::string& ip) { return false; }
  virtual bool ledsSave(const CamLedPins& p) { return false; }
  // The first sealed-message number the next start may use, in flash, never in a backup. Numbers must never repeat, so
  // they are reserved a block ahead and a start, even after a power cut, begins after the last block.
  virtual bool sealReserve(uint32_t next) { return false; }
};

// The settings at the start. One the pages change later is held by the part it concerns: health alarm and re-arm time by
// CamAlarm, NVR address by CamOnvifEvents, webhook by CamWebhookSender, MQTT by CamMqttClient, schedule and LEDs by CamWeb.
struct CamConfig {
  CamChip* chip = nullptr;  // the board's parts, which outlive the server; any may be left out
  CamRadio* radio = nullptr;
  CamStore* store = nullptr;
  CamTelegramLink* telegram = nullptr;  // HTTPS to Telegram, on a task of its own; none, and Telegram is never used
  // A second, for listening for commands: each request waits up to CamWebhookSender::LISTEN_WAIT_S for one to come, so
  // it must not hold up the messages on the first. None, and commands are never heard.
  CamTelegramLink* telegramListen = nullptr;
  // Open-Meteo's forecast address, which the place is added to; empty for no weather.
  std::string weatherUrl = "https://api.open-meteo.com/v1/forecast";
  std::string fsRoot = "/littlefs";
  std::string webPassword;                       // when set, the web port requires Digest login as "admin"
  std::string hostName;                          // the name shown in the web menu, such as esp-alarmhub.local
  std::string setupName = "esp-alarmhub-setup";  // its setup network's name, for the hub's label
  std::string setupAddress = "192.168.4.1";      // where visitors to the setup network are sent
  uint16_t onvifPort = 8899;                     // ONVIF requests only
  uint16_t webPort = 80;                         // the web pages, their API and sensor reports
  uint16_t captivePort = 80;                     // answered only while the setup network is open, because phones probe it; 0 for none
  std::string onvifPassword;                     // when set, ONVIF and RTSP need the user admin and this password
  bool healthAlarm = false;                      // a silent node or low battery also raises an NVR alarm
  CamSchedule schedule;
  CamLedPins leds;         // checked against the board's pins before use, as a backup from another board may hold any
  std::string espNowKey;   // signs the ESP-NOW messages of nodes not paired
  std::string pairingKey;  // the hub's X25519 private key, as 64 hex digits; empty turns pairing off
  CamWebhook webhook;
  // SHA-1 of the built-in setup network password, so the Overview can flag a web password still equal to it.
  std::string setupPasswordHash;
  CamMqtt mqtt;
  // Disarmed, alerts are logged only; armed home, interior sensors are. Kept across restarts.
  CamArmMode armMode = CAM_ARMED_AWAY;
  int64_t disarmedUntil = 0;     // see camTimedDisarmOver; 0 for a disarm without an end
  uint32_t rearmMinutes = 0;     // how long a disarm from Home Assistant lasts; 0 until armed again
  int64_t backupAt = 0;          // when the last sealed backup was made, by the hub's clock; 0 for none known
  int64_t recordedAt = 0;        // when someone last found a test alert's recording on the NVR; 0 for never
  bool videoLossSet = false;     // someone said the NVR alarms when the hub's channel loses video
  int backupPaired = 0;          // and how many nodes were paired then, so one paired since asks for a new backup
  std::string firmwareVersion;   // told to Home Assistant, and the pages, which check for a newer release
  std::string board;             // which build, as the release files are named: esp32s3
  std::string firmwareKey;       // the Ed25519 public key, as 64 hex digits, that signs updates (s2o_fw_sig.h)
  uint32_t firmwareRelease = 0;  // this firmware's release number; an update with a lower one is refused
  std::string nvrIp;             // only for the connection status on the NVR page; the hub never contacts the NVR
  uint16_t rtspPort = 8554;
  uint16_t discoveryPort = 3702;
  bool loopbackOnly = false;  // PC test build: nothing leaves this machine
  uint32_t holdMs = 10000;
  // The picture buffer, reserved at the start: CAM_MAX_PICTURE with PSRAM, else CAM_MAX_FRAME (cam_storage.h).
  size_t pictureMax = 32 * 1024;
  uint32_t silentMs = 3UL * 3600UL * 1000UL;  // a known sensor quiet for this long is reported as silent
  std::string sensorToken;                    // when set, /sensor requires token=<value>
  std::string serial = "000000000000";
  std::string startReason;         // why the hub last started, for the "hub started" event
  bool startPlanned = false;       // asked for: an update, the restart button, new settings; not a crash or a power cut
  uint32_t notificationsLost = 0;  // notifications waiting when the hub stopped, which the restart lost
  bool firmwareChanged = false;    // it ran another firmware, or none that said, before this start
  std::string firmwareBefore;      // that firmware's version; empty when not known
  std::string snapshotSecret;      // random and kept on the hub; keys the snapshot address's token
  // The storage would not mount and was not blank, so it was left unerased (it holds the keys, sensors and history).
  bool storageFailed = false;
  uint32_t sealStart = 0;     // the first number of the hub's sealed messages: where the last start's left off, see sealReserve
  bool sealStartKept = true;  // false when the start could not save the block it reserved: nothing is sealed until one is
  std::string extraHosts;     // other names the web port answers to, comma-separated, such as a router's name for it
  bool watchNvr = true;       // log and send alerts the NVR was not listening for
};
