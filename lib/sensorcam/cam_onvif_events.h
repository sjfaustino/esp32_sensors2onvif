// How the NVR hears of an alert: ONVIF event subscriptions, pushes, WS-Discovery, and whether it is listening. Pulls are
// answered over HTTP by CamWeb.
#pragma once
#include <stdint.h>
#include <functional>
#include <string>
#include "cam_alarm.h"
#include "cam_config.h"
#include "cam_post.h"
#include "cam_sensors.h"
#include "cam_subs.h"

class CamOnvifEvents {
 public:
  // cfg holds the start-up settings, which never change; what the pages change later is the part's own. It and alarm outlive this.
  CamOnvifEvents(const CamConfig& cfg, const CamAlarm& alarm, CamChip& chip, std::function<std::string()> localIp);
  void begin();      // opens the discovery socket, and keeps a place for the NVR's subscription
  void networkUp();  // after each Wi-Fi (re)connect: the socket again, and a hello to anyone listening
  // Marks subscriptions owed a new state and starts their pushes, within maxShared sockets with the others.
  void tick(uint32_t now, int otherSockets, int maxShared);
  void watch(fd_set& rd, fd_set& wr, int& maxFd) const;
  void serve(fd_set& rd, fd_set& wr, uint32_t now);
  int pushCount() const;  // pushes under way, each holding a socket
  // A push could not have a socket, as the network stack had none left, since the last call: see CamWeb::makeRoomForPush.
  bool takeStarved() {
    bool was = starved_;
    starved_ = false;
    return was;
  }
  // Listening: it holds a subscription whose last push arrived, or which pulled within the last minute (any subscriber
  // without an NVR address set). Not once its video stopped CAM_NVR_VIDEO_GONE_MS ago, as an unplugged NVR drops video at
  // once while its subscription lingers.
  bool nvrListening(uint32_t now) const;
  void nvrVideo(bool playing, uint32_t now);               // from CamVideo: the NVR's video started, or its last stream stopped
  void setVideoGoneMs(uint32_t ms) { videoGoneMs_ = ms; }  // for the PC tests
  // Whether the NVR has been shown an alert on since at; see CamSub::told. With no NVR address set, any subscriber counts.
  bool nvrToldSince(uint32_t at) const;
  const std::string& nvrIp() const { return nvrIp_; }  // empty when not set
  void setNvr(const std::string& ip);                  // its subscriptions are then the last pushed out for room
  SubTable& subs() { return subs_; }
  const SubTable& subs() const { return subs_; }

 private:
  void openDiscovery();
  void startPush(int i, uint32_t now);
  void serviceDiscovery();

  const CamConfig& cfg_;
  const CamAlarm& alarm_;
  CamChip* chip_;
  std::function<std::string()> localIp_;
  std::string nvrIp_;
  bool videoStopped_ = false;
  uint32_t videoStoppedAt_ = 0;
  uint32_t videoGoneMs_ = CAM_NVR_VIDEO_GONE_MS;
  SubTable subs_;
  MotionSignal signal_;
  CamPost notify_[SubTable::SIZE];  // the event pushes, one for each subscription
  // Which subscription each push is for, as a new Subscribe may take the entry meanwhile.
  uint32_t pushFor_[SubTable::SIZE] = {0};
  bool pushFirst_[SubTable::SIZE] = {false};
  bool pushActive_[SubTable::SIZE] = {false};  // the push says an alert is on
  uint32_t pushAt_[SubTable::SIZE] = {0};      // when it began
  // An alert began since its last push began, so one shorter than the wait for a push is still sent.
  bool onSince_[SubTable::SIZE] = {false};
  bool wasOn_ = false;    // an alert was on at the last tick
  bool starved_ = false;  // see takeStarved
  int udp_ = -1;          // discovery
  uint32_t messageNo_ = 1;
};
