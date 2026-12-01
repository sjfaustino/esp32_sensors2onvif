// One non-blocking POST: connect, send, then wait for the reply or close. For ONVIF pushes and the webhook.
#pragma once
#include <stdint.h>
#include <string>
#include "cam_net.h"
#include "cam_soap.h"

class CamPost {
 public:
  enum State : uint8_t { IDLE, CONNECTING, SENDING, WAIT_CLOSE };
  enum Start : uint8_t { STARTED, NO_SOCKET, REFUSED };
  // Takes request and starts sending. connectMs: to connect and send; replyMs: then to wait. NO_SOCKET changes nothing,
  // to retry; REFUSED failed at once.
  Start start(const HttpUrl& url, std::string& request, uint32_t connectMs, uint32_t replyMs, uint32_t now);
  bool idle() const { return state_ == IDLE; }
  int fd() const { return fd_; }  // -1 while idle
  void watch(fd_set& rd, fd_set& wr, int& maxFd) const;
  // True when it has just ended: result() is the status or error; delivered() whether all was sent and not answered
  // with 300 or more (an NVR closes without replying, which counts as delivered).
  bool service(bool readable, bool writable, uint32_t now);
  const char* result() const { return result_; }
  bool delivered() const { return delivered_; }

 private:
  void finish(const char* result, bool taken = true);
  State state_ = IDLE;
  int fd_ = -1;
  std::string out_;
  size_t outPos_ = 0;
  uint32_t deadline_ = 0, replyMs_ = 0;
  char result_[24] = "";
  bool delivered_ = false;
  char status_[12];  // the reply's first bytes, "HTTP/1.1 200", gathered until there are enough to read its code
  size_t statusLen_ = 0;
};

#ifdef CAM_TEST_HOOKS
extern int camPostSocketsFail;  // PC builds only: that many sockets are refused, as when the network stack has none left
#endif
