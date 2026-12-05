// What the NVR's own log and state say, worded for the daily check and the weekly summary: cameras that lost their video
// or were covered, motion, restarts, the disk, and which cameras are not recording. Read by CamCameras over NetIP.
#pragma once
#include <functional>
#include <string>
#include <vector>
#include "cam_fetch.h"

struct CamNvrReport {
  std::string why;  // empty when the NVR was read; else why not, in English
  const CamNvrStats* stats = nullptr;
  std::function<std::string(int)> nameOf;  // a channel's camera, by name
  std::vector<int> cameras;                // the channels with a camera, which should all be recording
  int hubChannel = 0;                      // the hub's own: its motion is the hub's alerts, so not counted as the cameras'
};

// Only what is wrong over the last day, or "no problems": a camera without video for 10 minutes or more in all, one
// covered, one not recording, the disk, a restart. "NVR: ..." as one part of the daily check.
std::string camNvrDailyText(const CamNvrReport& r);
// The week: the disk and how far back its recordings go, every camera that lost video or was covered, motion by camera,
// restarts, and what is wrong now.
std::string camNvrWeeklyText(const CamNvrReport& r);
