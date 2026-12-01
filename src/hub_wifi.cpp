#include <Arduino.h>  // first, before the network headers the hub's library brings

#include "hub_wifi.h"
#include <DNSServer.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <atomic>
#include "cam_board_rules.h"
#include "cam_timing.h"
#include "config.h"
#include "hub_restart.h"
#include "hub_settings.h"

static CamWifiPlan plan;       // which network to try, and when the setup network opens: cam_board_rules.h
static CamSetupButton button;  // a blank hub's open setup network waits for it: camSetupMayOpen
static DNSServer dnsServer;
static bool setupOpen = false;
static bool usingStatic = false;
// Counted on the Wi-Fi task, read in the loop.
static std::atomic<uint32_t> drops{0};
static std::atomic<uint8_t> dropReason{0};
static uint32_t dropsAtTry = 0;  // so a drop since the last try can be told from one before it

// A router that answers nothing looks, from the hub, just as a wrong fixed address does: a router restarting, or out
// of order, would have had a right address erased. So a start after that restart takes DHCP for as long as it runs and
// keeps the setting: a wrong address still cannot keep the hub unreachable, and a router outage cannot lose a right one.
static bool heldBack = false;
bool fixedAddressHeldBack() { return heldBack; }

static void tryNetwork(int i) {
  WiFi.disconnect(false);
  dropsAtTry = drops;
  IPAddress ip, mask, gateway, dns;
  usingStatic = !heldBack && settings.staticFor.length() && settings.staticFor == settings.wifiSsid[i] && ip.fromString(settings.staticIp) &&
                mask.fromString(settings.staticMask) && gateway.fromString(settings.staticGateway);
  // DHCP is asked for with the empty address, 0.0.0.0. Not INADDR_NONE: after the network headers that is lwIP's,
  // 255.255.255.255, which Wi-Fi took as a fixed address, so the hub joined a network without one and was never given
  // an address.
  if (usingStatic)
    WiFi.config(ip, gateway, mask, dns.fromString(settings.staticDns) ? dns : gateway);
  else
    WiFi.config(IPAddress(), IPAddress(), IPAddress());
  WiFi.begin(settings.wifiSsid[i].c_str(), settings.wifiPassword[i].c_str());
}

void wifiBegin() {
  heldBack = lastRestartCause() == RESTART_BAD_FIXED_ADDRESS;
  if (heldBack) Serial.println("The router did not answer the fixed address at the last start; DHCP until the next start.");
#if SETUP_BUTTON_PIN >= 0
  pinMode(SETUP_BUTTON_PIN, INPUT_PULLUP);
#else
  button.fitted = false;
#endif
  WiFi.persistent(false);  // the settings are kept in one place only, in hub_settings.cpp
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);          // power save loses multicast and adds latency
  WiFi.setAutoReconnect(false);  // keepOnNetwork chooses between the main and backup networks itself
  WiFi.setHostname(settings.hubName.c_str());
  WiFi.onEvent(
      [](WiFiEvent_t, WiFiEventInfo_t info) {
        drops++;
        dropReason = info.wifi_sta_disconnected.reason;
      },
      ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  if (settings.wifiSsid[0].length()) {
    tryNetwork(0);
    plan.triedFromStart(millis());
  }
}

// The two saved networks the other way round: the main one becomes the backup. Asked for over the USB cable, as a
// recovery: an older firmware made the backup the main network after a single outage. Restarts to take it.
bool swapNetworks() {
  if (!settings.wifiSsid[1].length()) return false;
  std::swap(settings.wifiSsid[0], settings.wifiSsid[1]);
  std::swap(settings.wifiPassword[0], settings.wifiPassword[1]);
  return storeWifi();
}

// Looks for the other network in the background; the one joined stays joined meanwhile. A scan the Wi-Fi page started
// earlier is dropped first, so its old list is not taken for this one.
static bool scanAsked = false;
static void scanForOther() {
  WiFi.scanDelete();
  scanAsked = WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING;
}

// WPA3 only, with protected management frames as WPA3 requires. Under WPA2, anyone who records a device joining could try
// passwords offline, as fast as their computer allows, and this password is usually the hub password. WPA3 lets them
// try only by asking the hub, one guess at a time. Should WPA3 not start, WPA2 is better than no setup network, as it
// is the way back onto the network.
static void startSetupNetwork(const std::string& password) {
  if (password.empty()) {
    WiFi.softAP(SETUP_AP_NAME);
    return;
  }
  wifi_config_t conf;
  bool wpa3 = WiFi.softAP(SETUP_AP_NAME, password.c_str(), 1, 0, 4, false, WIFI_AUTH_WPA3_PSK) && esp_wifi_get_config(WIFI_IF_AP, &conf) == ESP_OK;
  if (wpa3) {
    conf.ap.pmf_cfg.capable = true;
    conf.ap.pmf_cfg.required = true;
    conf.ap.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    wpa3 = esp_wifi_set_config(WIFI_IF_AP, &conf) == ESP_OK;
  }
  if (!wpa3) {
    Serial.println("The setup network could not start with WPA3; it uses WPA2 instead.");
    WiFi.softAP(SETUP_AP_NAME, password.c_str());
  }
}

// Pressed: a blank hub's setup network may open, for CAM_OPEN_SETUP_MS from the last press.
static void watchButton(uint32_t now) {
#if SETUP_BUTTON_PIN >= 0
  if (digitalRead(SETUP_BUTTON_PIN) == LOW) {
    if (!button.pressed) Serial.println("The button was pressed; a blank hub's setup network may open for 15 minutes.");
    button.pressed = true;
    button.pressedAt = now;
  }
#else
  (void)now;
#endif
}

// The setup network's password, from camSetupKey: open on a blank hub, whose setup page asks for a password first, and
// then only after its button (camSetupMayOpen).
static void openSetup() {
  std::string password;
  CamSetupKey key = camSetupKey(SETUP_AP_PASSWORD, settings.webPassword.c_str(), password);
  if (setupOpen || !camSetupMayOpen(key, button, millis(), 0)) {
    static uint32_t toldAt = 0;
    if (!setupOpen && key == CAM_SETUP_OPEN && (!toldAt || millis() - toldAt > 60000)) {
      toldAt = millis();
      Serial.println("Press the hub's BOOT button to open its setup network.");
    }
    return;
  }
  WiFi.disconnect(false);
  WiFi.mode(WIFI_AP_STA);
  startSetupNetwork(password);
  dnsServer.start(53, "*", WiFi.softAPIP());
  setupOpen = true;
  Serial.printf("Setup network %s is open at %s\n", SETUP_AP_NAME, WiFi.softAPIP().toString().c_str());
}

static void closeSetup() {
  dnsServer.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  setupOpen = false;
  Serial.println("Joined Wi-Fi; setup network closed.");
}

// Which of the two networks the hub is on, by the one joined: the plan already counts a try at the main network as
// back, and a try that fails would then tell the backup twice. Kept as it was while off both.
static bool onBackup = false;
static uint32_t backupAt = 0;
static int networkMove = 0;
static bool swapped = false;  // the networks were swapped since the last takeNetworksSwapped
// The name of the network joined, read once when it is joined rather than on every pass: each reading is a copy.
static String joinedName;
static bool joinedRead = false;

static void readJoined(bool connected) {
  if (connected && !joinedRead) joinedName = WiFi.SSID();
  joinedRead = connected;
}

static void noteWhichNetwork(bool connected, uint32_t now) {
  if (!connected || !settings.wifiSsid[1].length()) return;
  bool backup = joinedName == settings.wifiSsid[1] && joinedName != settings.wifiSsid[0];
  if (backup == onBackup) return;
  onBackup = backup;
  backupAt = now;
  networkMove = backup ? 1 : -1;
}

bool backupNetworkInfo(std::string& name, uint32_t& forS) {
  if (!onBackup) return false;
  name = settings.wifiSsid[1].c_str();
  forS = (millis() - backupAt) / 1000;
  return true;
}

int takeNetworkMove() {
  int move = networkMove;
  networkMove = 0;
  return move;
}

bool takeNetworksSwapped() {
  bool was = swapped;
  swapped = false;
  return was;
}

bool keepOnNetwork(bool connected, bool justLost, const std::string& nvrIp, bool nvrListening) {
  CamWifiPlan::Pass p;
  p.now = millis();
  p.connected = connected;
  p.justLost = justLost;
  p.turnedAway = drops != dropsAtTry && dropReason == WIFI_REASON_ASSOC_COMEBACK_TIME_TOO_LONG;
  p.haveMain = settings.wifiSsid[0].length() > 0;
  p.haveBackup = settings.wifiSsid[1].length() > 0;
  p.setupOpen = setupOpen;
  p.setupStations = setupOpen ? WiFi.softAPgetStationNum() : 0;
  if (scanAsked) {
    int16_t n = WiFi.scanComplete();
    p.scanDone = n != WIFI_SCAN_RUNNING;  // a scan that failed is done too, and saw nothing
    for (int i = 0; i < n; i++) {
      p.mainSeen = p.mainSeen || WiFi.SSID(i) == settings.wifiSsid[0];
      p.backupSeen = p.backupSeen || (settings.wifiSsid[1].length() && WiFi.SSID(i) == settings.wifiSsid[1]);
    }
    if (p.scanDone) scanAsked = false;
  } else {
    p.scanDone = true;  // the plan asked for one that could not start: done, having seen nothing
  }
  watchButton(p.now);
  // A blank hub's open setup network closes once its time is up and nobody is on it.
  std::string password;
  if (setupOpen && !camSetupMayOpen(camSetupKey(SETUP_AP_PASSWORD, settings.webPassword.c_str(), password), button, p.now, p.setupStations)) {
    dnsServer.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);
    setupOpen = false;
    p.setupOpen = false;
    Serial.println("The setup network's 15 minutes are up; press the button to open it again.");
  }
  IPAddress nvr;
  p.nvrSet = nvr.fromString(nvrIp.c_str()) && (uint32_t)nvr != 0;
  p.nvrElsewhere = p.nvrSet && connected && !camSameNetwork((uint32_t)WiFi.localIP(), (uint32_t)WiFi.subnetMask(), (uint32_t)nvr);
  p.nvrListening = nvrListening;
  readJoined(connected);
  const String& joined = joinedName;
  int act = plan.step(p);
  // The NVR is on the backup, not the main network: the backup becomes the main network, saved, before the network the
  // hub is on is noted, so the move is never told as onto the backup; it is told as a swap of its own.
  if (act & CamWifiPlan::SWAP) {
    std::string was = settings.wifiSsid[0].c_str();
    if (swapNetworks()) {
      plan.networksSwapped();
      Serial.printf("The NVR's address %s is on %s, not on %s: %s is now the main network.\n", nvrIp.c_str(), joined.c_str(), was.c_str(),
                    joined.c_str());
      onBackup = false;  // on the main network now, so its own event, not a move between them
      swapped = true;
    } else {
      Serial.println("The NVR is on the backup network, but the networks could not be swapped: nothing was saved.");
    }
  }
  noteWhichNetwork(connected, p.now);
  if (act & CamWifiPlan::CLOSE_SETUP) closeSetup();
  if (act & CamWifiPlan::OPEN_SETUP) openSetup();
  if (act & CamWifiPlan::TRY_MAIN) tryNetwork(0);
  if (act & CamWifiPlan::TRY_BACKUP) tryNetwork(1);
  if (act & (CamWifiPlan::TRY_MAIN | CamWifiPlan::TRY_BACKUP)) joinedRead = false;  // read again once joined, however quickly
  if (act & CamWifiPlan::STOP_TRYING) WiFi.disconnect(false);  // tries move the radio, which would drop whoever is on the setup network
  if (act & CamWifiPlan::SCAN) scanForOther();
  if ((act & (CamWifiPlan::TRY_MAIN | CamWifiPlan::TRY_BACKUP)) && connected) {
    const char* to = settings.wifiSsid[plan.trying()].c_str();
    if (plan.seekingNvr())
      Serial.printf("The NVR's address %s is not on %s, and the NVR is not listening; trying %s, where it may be.\n", nvrIp.c_str(), joined.c_str(),
                    to);
    else
      Serial.printf("The main network %s is back; leaving %s for it.\n", to, joined.c_str());
  }
  return plan.guest();
}

void serveSetupNetwork() {
  if (setupOpen) dnsServer.processNextRequest();
}

// Joined, and with an address to be reached at. Joined without one, the hub can reach neither the NVR nor anything
// else, so it counts as off the network: the plan then tries the backup and opens the setup network, as for a network
// that cannot be joined.
bool onNetwork() {
  static bool told = false;
  if (WiFi.status() != WL_CONNECTED) {
    told = false;
    return false;
  }
  uint32_t ip = WiFi.localIP();
  bool addressed = ip != 0 && ip != 0xFFFFFFFF;
  if (!addressed && !told) Serial.printf("Joined %s, but without an address; trying on as if off the network.\n", WiFi.SSID().c_str());
  told = !addressed;
  return addressed;
}

bool setupIsOpen() { return setupOpen; }
bool usingStaticAddress() { return usingStatic; }
uint32_t wifiDrops() { return drops; }
uint8_t wifiDropReason() { return dropReason; }

// The scan runs in the background so the video and ONVIF keep being served; the page asks again until it is done.
void networksInfo(CamJson& j) {
  j.str("name", std::string(settings.hubName.c_str()) + ".local" + (settings.webPort == 80 ? std::string() : ":" + std::to_string(settings.webPort)));
  j.str("current", settings.wifiSsid[0].c_str()).str("backup", settings.wifiSsid[1].c_str());
  int16_t n = WiFi.scanComplete();
  if (n < 0 && n != WIFI_SCAN_RUNNING) WiFi.scanNetworks(true);
  j.flag("scanning", n < 0).array("networks");
  for (int i = 0; i < n && i < 20; i++)
    j.object().str("ssid", WiFi.SSID(i).c_str()).num("rssi", WiFi.RSSI(i)).flag("open", WiFi.encryptionType(i) == WIFI_AUTH_OPEN).end();
  if (n >= 0) WiFi.scanDelete();
  j.end();
}

bool saveWifi(const std::string& ssid, const std::string& password, bool backup) {
  if (!rememberWifi(ssid, password, backup)) return false;
  if (!backup || WiFi.status() != WL_CONNECTED) requestRestart(RESTART_NEW_WIFI);  // a new backup needs no restart while the main network is working
  return true;
}

bool joinedInfo(CamJoined& j) {
  if (!onNetwork()) return false;
  j.ip = (uint32_t)WiFi.localIP();
  j.mask = (uint32_t)WiFi.subnetMask();
  j.network = WiFi.SSID().c_str();
  j.fixedFor = settings.staticFor.c_str();
  return true;
}

void addressInfo(CamJson& j) {
  j.str("type", "WiFi").flag("dhcp", !usingStatic).str("staticFor", settings.staticFor.c_str()).str("ip", WiFi.localIP().toString().c_str());
  j.str("mask", WiFi.subnetMask().toString().c_str()).str("gateway", WiFi.gatewayIP().toString().c_str()).str("dns", WiFi.dnsIP().toString().c_str());
  j.str("mac", WiFi.macAddress().c_str());
}

bool saveAddress(const CamAddress& a) {
  String network = WiFi.status() == WL_CONNECTED ? WiFi.SSID() : settings.wifiSsid[0];
  if (!a.dhcp && network.isEmpty()) return false;
  bool ok = storeAddress(a, network);
  if (ok) requestRestart(RESTART_NEW_SETTINGS);
  return ok;
}
