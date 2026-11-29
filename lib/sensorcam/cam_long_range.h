// Which nodes the hub answers in ESP-NOW's Long Range mode: those whose info says they send in it, while the radio hears
// it. The one rule, for the board's radio and the PC build alike, so a test of the PC build tests what the board does.
#pragma once
#include <stdint.h>
#include <string.h>
#include "cam_sensors.h"

class CamLongRange {
 public:
  // The radio hears and sends Long Range beside the usual modes. Until then nothing goes in it.
  void setAllowed(bool allowed) { allowed_ = allowed; }
  bool allowed() const { return allowed_; }

  // The node says it sends in Long Range, or no longer.
  void setNode(const uint8_t mac[6], bool on) {
    int i = find(mac);
    if (i >= 0 && !on) {
      memmove(macs_[i], macs_[i + 1], (size_t)(count_ - i - 1) * 6);
      count_--;
    } else if (i < 0 && on && count_ < CAM_MAX_SENSORS) {
      memcpy(macs_[count_++], mac, 6);
    }
  }
  bool listed(const uint8_t mac[6]) const { return find(mac) >= 0; }
  int count() const { return count_; }
  const uint8_t* at(int i) const { return macs_[i]; }

  // Whether a message to the node goes in Long Range. usual: in the usual mode whatever the node said, as for a resend
  // its firmware may not hear in Long Range (cam_confirm_rules.h).
  bool sendsInIt(const uint8_t mac[6], bool usual) const { return !usual && allowed_ && listed(mac); }

 private:
  int find(const uint8_t mac[6]) const {
    for (int i = 0; i < count_; i++)
      if (memcmp(macs_[i], mac, 6) == 0) return i;
    return -1;
  }
  bool allowed_ = false;
  uint8_t macs_[CAM_MAX_SENSORS][6] = {};
  int count_ = 0;
};
