// Asking the cameras and the NVR for things from the hub's loop, never waiting on them: one request and its answer on
// one connection (CamExchange); an HTTP request to a camera that answers its login (CamFetch); and the NVR's own NetIP,
// which the hub uses only to read its list of cameras. Each moves on a little each pass, so a slow or silent camera or
// NVR never holds up an alert.
#pragma once
#include <stdint.h>
#include <time.h>
#include <string>
#include <vector>
#include "cam_net.h"
#include "cam_soap.h"

// One request and its answer, over a TCP connection the caller may use again for the next request.
class CamExchange {
 public:
  enum State : uint8_t { IDLE, CONNECTING, SENDING, READING, DONE, FAILED };
  // Connects to ip:port and sends request; within timeoutMs the answer must be whole. False without a socket.
  bool start(const std::string& ip, uint16_t port, std::string request, uint32_t now, uint32_t timeoutMs);
  // Sends another request on the same connection, once an answer is DONE.
  void again(std::string request, uint32_t now, uint32_t timeoutMs);
  void watch(fd_set& rd, fd_set& wr, int& maxFd) const;
  // complete(answer so far): the length of a whole answer, or 0 for not yet; null: it ends when the connection closes.
  State service(bool readable, bool writable, uint32_t now, size_t (*complete)(const std::string&));
  std::string& answer() { return in_; }
  const char* why() const { return why_; }  // for FAILED, in English
  bool open() const { return fd_ >= 0; }
  int fd() const { return fd_; }
  void close();

 private:
  void fail(const char* why);
  State state_ = IDLE;
  int fd_ = -1;
  std::string out_, in_;
  size_t outPos_ = 0;
  uint32_t deadline_ = 0;
  const char* why_ = "";
};

// The Authorization header's value for a 401's challenge, Digest (MD5, with qop=auth when offered) or Basic; empty for a
// challenge of neither kind. cnonce: the client's own random text, for Digest.
std::string camHttpAuthorization(const std::string& challenge, const std::string& method, const std::string& uri, const std::string& user,
                                 const std::string& password, const std::string& cnonce);
// WS-Security's UsernameToken header for an ONVIF request: the password as a digest, with nonce (16 bytes) and created.
std::string camWsseHeader(const std::string& user, const std::string& password, const std::string& nonce, const std::string& created);

// Where an answer's header ends (head, before its last line break) and its body begins: at the first empty line, ended
// by CRLF or, as some cameras write it, a bare LF (measured: the NVR's GoAhead cameras end with "close\n\n").
bool camHttpHeadEnd(const std::string& in, size_t& head, size_t& body);

// An HTTP/1.0 request to a camera, GET, or POST with a body: a 401 is answered once with the login it asks for.
class CamFetch {
 public:
  static const size_t ANSWER_MOST = 1024 * 1024;  // a picture larger than this is not one the hub sends on
  bool start(const HttpUrl& url, const std::string& user, const std::string& password, const std::string& body, const std::string& type,
             const std::string& cnonce, uint32_t now);
  void watch(fd_set& rd, fd_set& wr, int& maxFd) const { x_.watch(rd, wr, maxFd); }
  bool service(bool readable, bool writable, uint32_t now);  // true once it has ended
  bool busy() const { return busy_; }
  int fd() const { return x_.fd(); }
  int status() const { return status_; }  // the answer's HTTP status; 0 when there was none
  std::string& body() { return body_; }
  const std::string& contentType() const { return type_; }
  const char* why() const { return why_; }  // when there was no answer, in English

 private:
  std::string request(const std::string& authorization) const;
  CamExchange x_;
  HttpUrl url_;
  std::string user_, password_, sendBody_, sendType_, cnonce_, body_, type_;
  bool busy_ = false, answered_ = false;
  int status_ = 0;
  uint32_t started_ = 0;
  const char* why_ = "";
};

// ---- the NVR's NetIP, reading only ----
//
// A 20-byte header, then a JSON body ending in "\n\0". The hub builds only the login (1000) and reads: a configuration
// (1042), the channel titles (1048), the recordings (1440), the log (1442) and the clock (1452). Any other message, such
// as 1506, which restarts the NVR, or 1450, which sets its clock, is refused here, so it can never be sent.
const uint16_t CAM_NETIP_LOGIN = 1000, CAM_NETIP_INFO_GET = 1020, CAM_NETIP_CONFIG_GET = 1042, CAM_NETIP_TITLES_GET = 1048,
               CAM_NETIP_FILES_GET = 1440, CAM_NETIP_LOG_GET = 1442, CAM_NETIP_TIME_GET = 1452;
std::string camNetIpHash(const std::string& password);  // the password as the login sends it
// The message, or empty for one the hub may not send.
std::string camNetIpMessage(uint32_t session, uint32_t seq, uint16_t id, const std::string& json);
size_t camNetIpComplete(const std::string& in);  // the length of the first whole message in in, or 0
// The first message's id and its JSON body; false for one that is not a NetIP message.
bool camNetIpRead(const std::string& message, uint16_t& id, std::string& json);

// A camera the NVR records, from its settings: its 1-based channel, the NVR's name for it, and how the NVR reaches it.
struct CamNvrCamera {
  int channel = 0;
  std::string name, ip, protocol, user, password;
  uint16_t port = 0;
};
// The NVR's cameras from its NetWork.RemoteDeviceV3 and ChannelTitle answers: each enabled channel with a whole IPv4
// address. titles may be empty, and then each is named for its channel. False when devices is not that answer.
bool camNvrCameras(const std::string& devices, const std::string& titles, std::vector<CamNvrCamera>& out);

// The NVR's clock, as it writes it ("2026-12-04 19:13:09", its own local time), counted in seconds as though it were UTC;
// false for anything else. The hub learns how far that is from its own clock by asking the time (1452).
bool camNvrTimeRead(const std::string& text, time_t& t);
std::string camNvrTimeText(time_t t);  // and back
// A recording the NVR keeps, by its clock; motion: one it made for motion ([M]) rather than all the time ([R]).
struct CamNvrRecording {
  time_t begin = 0, end = 0;
  bool motion = false;
};
// The recordings in an OPFileQuery answer (1441). A channel with none answers with no list: an empty one, still true.
// False when it is not that answer.
bool camNvrRecordings(const std::string& answer, std::vector<CamNvrRecording>& out);
// A motion entry of the NVR's log, as "MotionDetect,9": its channel, from 1, starting or stopping, by the NVR's clock.
struct CamNvrMotion {
  time_t at = 0;
  int channel = 0;
  bool start = false;
};
// The motion entries of an OPLogQuery answer (1443), added to out; entries: how many it held, motion or not, and last
// the position of the last, for the next page. False when it is not that answer.
bool camNvrLog(const std::string& answer, std::vector<CamNvrMotion>& out, size_t& entries, long long& last);

// What the NVR's log and state say of a span, for the daily check and the weekly summary: each channel's video lost,
// covered (the NVR's "video blind") and motion, how often and for how long; its restarts and its disk cleared; and,
// asked apart, its disk and which channels record now. Times by the NVR's clock.
struct CamNvrChannelStats {
  int channel = 0;  // from 1
  uint32_t lossCount = 0, lossS = 0, blindCount = 0, blindS = 0, motionCount = 0;
  time_t lossOpen = 0, blindOpen = 0;        // a start not yet stopped; 0 for none
  time_t lossLast = 0;                       // the latest start of video lost, for a second one with no stop between
  bool lossSeen = false, blindSeen = false;  // an entry of that kind read, so a stop alone began before the span
};
// Video lost logged twice with no "back" between, as around a restart of the NVR: whether it came back between is told
// by the recordings, as a channel without video records nothing.
struct CamNvrDoubt {
  int channel = 0;
  time_t lost = 0, again = 0;
};
struct CamNvrStats {
  static const size_t DOUBTS_MOST = 16;
  time_t from = 0, to = 0;  // the span, by the NVR's clock
  std::vector<CamNvrDoubt> doubts;
  std::vector<CamNvrChannelStats> channels;
  int restarts = 0, diskCleared = 0;
  bool logCut = false;  // more of the log than the hub reads: the latest entries were left out
  bool storageRead = false;
  long long totalMb = 0, freeMb = 0;
  time_t oldest = 0;  // the oldest recording kept; 0 when not known
  int disks = 0, diskErrors = 0;
  bool stateRead = false;
  std::vector<int> recording, lossNow;  // the channels recording now, and those with video lost now
  CamNvrChannelStats& channel(int n);
};
// Adds an OPLogQuery answer's entries to s; entries and last as camNvrLog's. False when it is not that answer.
bool camNvrLogStats(const std::string& answer, CamNvrStats& s, size_t& entries, long long& last);
// Ends the span: what is still going on counts up to s.to.
void camNvrStatsEnd(CamNvrStats& s);
// The disk from a StorageInfo answer (1021), and the channels from a WorkState one; false when not that answer.
bool camNvrStorage(const std::string& answer, CamNvrStats& s);
bool camNvrWorkState(const std::string& answer, CamNvrStats& s);
// The doubt's channel's recordings between its two starts: one that begins after the first is when the video came back,
// so that time was not lost, and the second start is a loss of its own. Without one, it stays lost all through.
void camNvrStatsBack(CamNvrStats& s, const CamNvrDoubt& d, const std::vector<CamNvrRecording>& recordings);

// The picture address an ONVIF camera gives in its GetSnapshotUri answer, or empty, as many give none.
std::string camOnvifSnapshotUri(const std::string& answer);
std::string camOnvifMediaAddress(const std::string& capabilities);  // the media service, from GetCapabilities
// Each profile's token, from GetProfiles, at most most of them: most cameras give their main stream first, then the rest.
std::vector<std::string> camOnvifProfiles(const std::string& profiles, size_t most);
// A JPEG's size in pixels, from its start of frame; false for one that has none before its picture data.
bool camJpegSize(const std::string& jpeg, int& width, int& height);
