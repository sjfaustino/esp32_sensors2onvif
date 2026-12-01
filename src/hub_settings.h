// The hub's saved settings: what is kept in flash (NVS), and the values loaded from it at start.
// These functions only store. Whether a change needs a restart, or the clock or Wi-Fi to be touched, is up to the caller.
#pragma once
#include <Arduino.h>
#include <string>
#include "cam_server.h"

struct HubSettings {
  String wifiSsid[2], wifiPassword[2];  // [0] is the main network, [1] the backup
  uint16_t onvifPort = 0, webPort = 0, rtspPort = 0;
  String hubName, webPassword, sensorToken;
  String extraHosts;   // other names the web port answers to, comma-separated
  String espNowKey;    // sensor nodes sign their ESP-NOW messages with it
  String pairingKey;   // the hub's X25519 private key, for pairing nodes; made once, kept by a reset, and in backups
  String snapshotKey;  // keys the snapshot address's token; never shown, and not in backups
  CamWebhook webhook;
  CamMqtt mqtt;
  CamArmMode armMode = CAM_ARMED_AWAY;  // not in backups, so restoring one never disarms the hub
  int64_t disarmedUntil = 0;            // a timed disarm's end: see camTimedDisarmOver
  uint16_t rearmMinutes = 0;            // how long a disarm from Home Assistant lasts; 0 until armed again
  int64_t backupAt = 0;                 // when the last sealed backup was made; 0 for none
  int64_t recordedAt = 0;               // when a test alert's recording was last found on the NVR; 0 for never
  bool videoLossSet = false;            // the NVR alarms when the hub's channel loses video, as someone said
  int backupPaired = 0;                 // how many nodes were paired then
  bool healthAlarm = false;
  // A fixed address belongs to one WiFi network, because the main and backup networks can use different address ranges.
  String staticFor, staticIp, staticMask, staticGateway, staticDns;
  std::string nvrIp;
  bool timeNtp = true;
  String ntpServer;
  int tzOffset = 0, tzDst = 0;
  CamSchedule schedule;
  CamLedPins leds;
};
extern HubSettings settings;

// Settings saved on the web page win over the defaults compiled in from config.h and secrets.h. Makes the sensor
// token and the ESP-NOW key the first time.
void loadSettings();

bool storeSettings(const CamSettings& s);  // ports, name and web password
// Where this start's sealed messages begin, in start, reserving the block after it; false when that could not be saved.
bool takeSealStart(uint32_t block, uint32_t& start);
void forgetPorts();  // keeps the name and password, which cannot stop the ports from opening
bool storeWifi();    // both networks, as they are in settings
// A network saved on the page: the main network, whose old one becomes the backup, or the backup.
bool rememberWifi(const std::string& ssid, const std::string& password, bool backup);
bool storeTime(const CamTime& t);
// The firmware version the hub ran at its last start, empty for none known, and now this one.
std::string firmwareBefore(const char* now);
bool storeAddress(const CamAddress& a, const String& network);  // a fixed address for that network, or DHCP
bool resetSettings();
bool forgetKeys();  // the sensor token, ESP-NOW key, pairing key and snapshot secret; loadSettings makes new ones  // erases everything except what
                    // the sensors need to keep reporting

std::string backupText();
bool restoreText(const std::string& text);  // all or nothing

// Where the hub's library keeps what it saves, on this board: in flash, through the functions above, and those below.
// settingsSave and restoreText are in main.cpp, which applies them.
class HubStore : public CamStore {
 public:
  bool settingsSave(const CamSettings& s) override;
  bool passwordSave(const std::string& password) override;
  bool healthSave(bool alarm) override;
  std::string backupText() override { return ::backupText(); }
  bool restoreText(const std::string& text) override;
  bool scheduleSave(const CamSchedule& s) override;
  bool webhookSave(const CamWebhook& w) override;
  bool armedSave(CamArmMode mode, int64_t until) override;
  bool rearmSave(uint32_t minutes) override;
  bool backupNoted(int64_t at, int paired) override;
  bool recordingConfirmed(int64_t at) override;
  bool videoLossSave(bool set) override;
  bool mqttSave(const CamMqtt& m) override;
  bool nvrSave(const std::string& ip) override;
  bool ledsSave(const CamLedPins& p) override;
  bool sealReserve(uint32_t next) override;
};
