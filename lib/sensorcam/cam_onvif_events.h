// How the NVR hears of an alert: its ONVIF event subscriptions, the events pushed to those that take pushes, and the
// WS-Discovery that lets it find the hub. Whether the NVR is listening is worked out here too. SensorCamServer owns one;
// the subscriptions that pull are answered over HTTP, by CamWeb.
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
  // Marks every subscription as owed the new state when an alert starts or ends, and starts the pushes owed. Pushes
  // share the sockets with others: each starts only while those and the pushes open stay within maxShared.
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
  // The NVR is listening when it holds a subscription and either the last event pushed to it arrived, or, for one that
  // pulls events, it asked for events within the last minute. With no NVR address set, any subscriber counts. Not once
  // the video it kept open stopped CAM_NVR_VIDEO_GONE_MS ago and has not started again: its subscription lasts until it
  // has been quiet for CAM_SUB_IDLE_MS, but an NVR that loses power, as when someone pulls its plug, drops its video at once.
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
  // Which subscription each push is for, and whether it is its first: a Subscribe that takes the entry meanwhile is
  // another subscription, and the end of a push to the one before tells nothing of it.
  uint32_t pushFor_[SubTable::SIZE] = {0};
  bool pushFirst_[SubTable::SIZE] = {false};
  bool pushActive_[SubTable::SIZE] = {false};  // the push says an alert is on
  uint32_t pushAt_[SubTable::SIZE] = {0};      // when it began
  // An alert began since the last push to it began. An alert shorter than the wait for a push before it would else end
  // before its push went, which would then say no alert, and the NVR would never record it.
  bool onSince_[SubTable::SIZE] = {false};
  bool wasOn_ = false;    // an alert was on at the last tick
  bool starved_ = false;  // see takeStarved
  int udp_ = -1;          // discovery
  uint32_t messageNo_ = 1;
};
