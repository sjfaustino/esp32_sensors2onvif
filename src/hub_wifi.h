// Wi-Fi: the main and backup networks, the setup network the hub opens when neither works, and a fixed address. The
// saved networks are in settings, from hub_settings.h.
#pragma once
#include <stdint.h>
#include <string>
#include "cam_server.h"

void wifiBegin();  // in setup(): the radio's settings, and the first try at the main network
// Off the network: keep asking, on the main network then the backup, with the setup network open behind them. True while
// someone is on the setup network. Once a pass; justLost: the connection went since the last pass. nvrIp, the NVR's
// address (empty for none), and whether it listens, choose the network the hub belongs on (CamWifiPlan).
bool keepOnNetwork(bool connected, bool justLost, const std::string& nvrIp, bool nvrListening);
void serveSetupNetwork();  // once a pass: its name lookups, which send every name to the setup page

bool onNetwork();  // joined, and with an address: joined without one counts as off
bool setupIsOpen();
bool usingStaticAddress();  // a fixed address, not DHCP, on the network the hub is on
bool swapNetworks();        // the main and backup networks the other way round, saved; see hub_wifi.cpp
// The setup network opened beside the Wi-Fi the hub is on, for SETUP_TEST_MS and while someone is on it, so a phone can
// be tried on it with no time off the network. Over USB only. False when it is open already, or the hub has no password.
bool openSetupForTest();
// On the backup network, by the network actually joined: its name and seconds on it. False on the main one.
bool backupNetworkInfo(std::string& name, uint32_t& forS);
// +1 when the hub joined its backup network since the last call, -1 when it got back on its main one, else 0.
int takeNetworkMove();
bool takeNetworksSwapped();  // true once after the hub made its backup the main network, as the NVR is on it
std::string wifiState();     // what the Wi-Fi rules know, in a line: CamWifiPlan::describe
uint32_t wifiDrops();        // since the start, for the heartbeat and the radio test
uint8_t wifiDropReason();    // the last drop's, as Wi-Fi gives it

// For the pages.
void networksInfo(CamJson& j);  // the setup page's: the saved networks and those in range
bool saveWifi(const std::string& ssid, const std::string& password, bool backup);
void addressInfo(CamJson& j);
bool joinedInfo(CamJoined& j);  // see CamRadio::joined
bool saveAddress(const CamAddress& a);
