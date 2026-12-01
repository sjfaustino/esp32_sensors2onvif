// A week of hourly health for Device info: least free memory, weakest Wi-Fi signal, and minutes the NVR listened. Needs
// the clock; saved as each hour ends, so a restart keeps it.
#pragma once
#include <stdint.h>
#include <time.h>
#include <string>
#include "cam_json.h"

struct CamHealthHour {
  uint32_t hour = 0;       // hours since 1970, by the hub's clock
  uint16_t lowKb = 0;      // the least free memory seen in it, in KB
  int8_t rssi = 0;         // the weakest Wi-Fi signal seen, dBm; 0 when the hub was never on Wi-Fi in it
  uint8_t upMinutes = 0;   // minutes of it the hub was running and looked
  uint8_t nvrMinutes = 0;  // and of those, the minutes the NVR was listening
};

class CamHealthHistory {
 public:
  static const int HOURS = 7 * 24;
  // One sample every few seconds (rssi 0 off Wi-Fi; spanMs since the last). True when an hour just ended, to save.
  bool sample(time_t now, uint32_t freeBytes, int rssi, bool nvrListening, uint32_t spanMs);
  // The week's hours, oldest first, as [[start, lowKb, rssi, upMinutes, nvrMinutes], ...]; hours off are missing.
  void hours(CamJson& j) const;
  std::string text() const;            // the hours ended, one line each, to save
  void read(const std::string& text);  // what text() wrote; a line that does not read is left out
  int ended() const { return count_; }

 private:
  void push(const CamHealthHour& h);
  const CamHealthHour& at(int i) const { return ring_[(first_ + i) % HOURS]; }
  CamHealthHour ring_[HOURS];  // the hours ended, oldest at first_
  int first_ = 0, count_ = 0;
  CamHealthHour current_;  // the hour under way, once started_
  bool started_ = false;
  uint32_t upMs_ = 0, nvrMs_ = 0;
};
