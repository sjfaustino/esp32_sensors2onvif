// The NVR's cameras as the hub knows them, for a photo with each alert: the list and each camera's login, brought in from
// the NVR over NetIP (reading only), each one's picture address once a test finds it, and the last picture fetched.
// Kept in cameras.txt, which the file API never sends, as it holds the logins; a settings backup carries it sealed. One
// thing at a time, moved on each pass, never waiting.
#pragma once
#include <stdint.h>
#include <functional>
#include <string>
#include <vector>
#include "cam_config.h"
#include "cam_fetch.h"
#include "cam_json_read.h"
#include "cam_storage.h"

struct CamCamera {
  int channel = 0;  // the NVR's, from 1
  std::string name, ip, protocol, user, password;
  uint16_t port = 0;  // where the NVR reaches it: ONVIF's port, or NetIP's
  // Where its pictures came from, once a test found them: the largest, its main stream's, and the smallest, its
  // sub-stream's; the same when it gives only one size; empty until then. Each size as "1920x1080", if it could be read.
  std::string picture, pictureSub, mainSize, subSize;
  const std::string& address(bool sub) const { return sub && !pictureSub.empty() ? pictureSub : picture; }
  std::string result;  // how the last test went, in English
};

class CamCameras {
 public:
  static const char FILE[];                // "cameras.txt"
  static const uint16_t NVR_PORT = 34567;  // NetIP's
  CamCameras(const CamStorage& storage, CamChip& chip) : storage_(storage), chip_(chip) {}
  void begin();  // reads the file

  // Reads the NVR's cameras, keeping each one's picture address where it is the same camera. user and password: the
  // NVR's login; an empty password keeps the saved one. False while another job runs.
  // hubIp: the hub's own address, as the NVR records it too: left out, as the hub takes no picture of itself.
  bool startImport(const std::string& nvrIp, const std::string& hubIp, const std::string& user, const std::string& password, bool keepPassword,
                   uint32_t now);
  // Finds the camera's picture addresses: ONVIF's for each profile, the usual ones of each make, and the ones it had,
  // each fetched; the largest picture is its main stream's, the smallest its sub-stream's.
  bool startTest(int channel, uint32_t now);  // false while another job runs, or for no such camera
  // A photo from the camera of that name, for an alert: fetched from its picture address once the hub is free, then
  // given to onPhoto with its caption; sub: from its sub-stream's address, when it has one. False for no such camera, one with no picture address
  // yet, one asked within PHOTO_GAP_MS, or when PHOTOS_WAITING already wait.
  bool photo(const std::string& camera, const std::string& caption, bool sub, uint32_t now);
  std::function<void(const std::string& caption, const std::string& jpeg)> onPhoto;
  static const uint32_t PHOTO_GAP_MS = 10000;
  static const size_t PHOTOS_WAITING = 4;
  // A camera that cannot be reached, or gives no picture, is asked again: cameras drop off the network for moments.
  static const int PHOTO_TRIES = 3;
  static const uint32_t PHOTO_RETRY_MS = 4000;
  // The photos that failed every try, by camera, since the daily check last told them; it clears them.
  struct PhotoFailure {
    int channel = 0;
    int count = 0;
    std::string why;  // the last, in English
  };
  const std::vector<PhotoFailure>& photoFailures() const { return photoFailures_; }
  void clearPhotoFailures() { photoFailures_.clear(); }

  // What the NVR has over a span of the hub's clock, for the Timeline: each of those channels' recordings, and the
  // motion its log noted on any channel, read over NetIP (reading only) with the saved login, its clock matched to the
  // hub's. False while another job runs. nvrLookJson gives how it went, and what it found.
  bool startNvrLook(const std::string& nvrIp, time_t from, time_t to, const std::vector<int>& channels, uint32_t now);
  std::string nvrLookJson() const;
  static const time_t LOOK_SPAN_MOST = 6 * 3600;
  static const int LOOK_LOG_PAGES = 8;            // of 128 entries each; measured: the NVR gives at most 128 an answer
  int hubChannel() const { return hubChannel_; }  // the NVR's channel for the hub, found by the import; 0 if none

  // What the NVR's log says of a span of the hub's clock, its disk, and which channels record now, for the daily check
  // and the weekly summary: read over NetIP (reading only) with the saved login. False while another job runs.
  // statsResult: "" before any, "looking", "found", or why not, in English.
  bool startNvrStats(const std::string& nvrIp, time_t from, time_t to, uint32_t now);
  const CamNvrStats& nvrStats() const { return stats_; }
  const std::string& statsResult() const { return statsResult_; }
  long long statsOffset() const { return statsOffset_; }  // the hub's clock less the NVR's
  static const int STATS_LOG_PAGES = 60;                  // a busy week's log is about 13

  void watch(fd_set& rd, fd_set& wr, int& maxFd) const;
  void service(fd_set& rd, fd_set& wr, uint32_t now);
  bool busy() const { return job_ != NONE; }  // a socket in use, counted with the hub's
  const std::vector<CamCamera>& list() const { return cameras_; }
  const CamCamera* find(int channel) const;
  // The last picture fetched, a JPEG, and its camera; empty when there is none.
  const std::string& picture() const { return picture_; }
  int pictureChannel() const { return pictureChannel_; }
  std::string pageJson() const;  // never the passwords
  // The file, as the sealed backup carries it, and back from one.
  std::string fileText() const;
  bool restore(const std::string& text);

 private:
  enum Job : uint8_t { NONE, IMPORT, TEST, PHOTO, LOOK, STATS };
  enum Step : uint8_t { LOGIN, DEVICES, TITLES, CAPABILITIES, PROFILES, SNAPSHOT_URI, PICTURE, CLOCK, RECORDINGS, LOG, STORAGE, WORK_STATE };
  bool startNvr(const std::string& nvrIp, uint32_t now);  // the login, on a new connection; false with no socket
  bool loggedIn(const CamJsonValue& answer);              // the login's answer: its session, if it was let in
  void importStep(fd_set& rd, fd_set& wr, uint32_t now);
  void lookStep(fd_set& rd, fd_set& wr, uint32_t now);
  void finishLook(const std::string& result);
  void statsStep(fd_set& rd, fd_set& wr, uint32_t now);
  void finishStats(const std::string& result);
  std::string statsAsk() const;
  std::string lookAsk() const;  // the request for the look's step_
  void importDone(const std::string& titles);
  void finishImport(const std::string& result);
  void testStep(fd_set& rd, fd_set& wr, uint32_t now);
  void photoStep(fd_set& rd, fd_set& wr, uint32_t now);
  void nextPhoto(uint32_t now);
  void nextCandidate(uint32_t now);
  void addCandidate(const std::string& url);  // once only, and no more than CANDIDATES_MOST
  void nextSnapshotUri(uint32_t now);         // ONVIF's picture address for the next profile, or on to the addresses
  void finishTest(const std::string& result);
  bool startSoap(const std::string& url, const std::string& body, bool login, uint32_t now);
  std::string randomText(int bytes);
  bool save();

  const CamStorage& storage_;
  CamChip& chip_;
  std::vector<CamCamera> cameras_;
  std::string nvrUser_ = "admin", nvrPassword_;
  Job job_ = NONE;
  Step step_ = LOGIN;
  CamExchange x_;   // the NVR's
  CamFetch fetch_;  // a camera's
  uint32_t session_ = 0, seq_ = 0;
  std::string sessionId_, devices_, hubIp_;
  int hubChannel_ = 0;
  struct Look {
    time_t from = 0, to = 0;  // the hub's clock
    std::vector<int> channels;
    size_t next = 0;                                          // the channel being asked for
    long long offset = 0;                                     // the hub's clock less the NVR's
    std::vector<std::pair<int, CamNvrRecording>> recordings;  // by channel, the NVR's clock
    std::vector<CamNvrMotion> motion;
    long long logLast = -1;  // the log's last position read
    int logPages = 0;
    bool logCut = false;  // more than LOOK_LOG_PAGES pages: the latest entries were left out
    std::string result;   // "" before any, "looking", "found", or why not, in English
  };
  Look look_;
  CamNvrStats stats_;
  std::string statsResult_;
  time_t statsFrom_ = 0, statsTo_ = 0;  // the hub's clock
  long long statsOffset_ = 0, statsLast_ = -1;
  int statsPages_ = 0;
  size_t statsDoubt_ = 0;     // the doubt whose recordings are being asked for
  std::string importResult_;  // "" before any, "looking", "found", or why not, in English
  int found_ = 0;
  int testing_ = 0;  // the camera under test
  std::string media_;
  std::vector<std::string> candidates_;  // picture addresses still to try
  std::vector<std::string> profiles_;    // ONVIF's profiles still to ask the picture address of
  static const size_t CANDIDATES_MOST = 40, PROFILES_MOST = 4;
  size_t tried_ = 0;  // addresses tried in this test, of CANDIDATES_MOST
  struct Found {
    std::string url, size;
    long long pixels = -1;  // -1 for none yet; 0 for a picture whose size could not be read
  };
  Found largest_, smallest_;            // of this test's pictures
  std::vector<std::string> deadPorts_;  // "host:port" that would not connect: the rest of its addresses are not tried
  std::string picture_;
  int pictureChannel_ = 0;
  struct Photo {
    int channel;
    std::string caption;
    bool sub;
    int tries;       // made before this one
    uint32_t after;  // not before, for a try again
  };
  Photo photo_;  // the one being fetched
  std::vector<PhotoFailure> photoFailures_;
  void photoFailed(const std::string& why, uint32_t now);
  std::vector<Photo> photos_;  // waiting their turn
  std::string photoCaption_, photoResult_;
  struct Asked {
    int channel;
    uint32_t at;
  };
  std::vector<Asked> asked_;  // when each camera's last photo was asked, for PHOTO_GAP_MS
};
