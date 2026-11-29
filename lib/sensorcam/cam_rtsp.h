// An RTSP request as the hub reads it: the NVR's video connection, open all day, so it is fuzzed like the other parsers
// of what reaches the hub from outside (test/fuzz/fuzz_parsers.cpp). CamVideo answers it.
#pragma once
#include <string>

struct CamRtspRequest {
  std::string method;         // as OPTIONS, DESCRIBE, SETUP, PLAY or TEARDOWN; empty for none
  std::string uri;            // repeated in a DESCRIBE's Content-Base
  std::string cseq;           // repeated in every reply
  std::string authorization;  // the Authorization header, for the login
  bool tcp = false;           // the Transport header asks for TCP, the only transport the hub sends
  bool channelBad = false;    // it names an interleaved channel that is not a number from 0 to 254
  int channel = 0;            // the first of the pair it names; 0 when it names none
};

// What the reply repeats, the URI and CSeq, comes back without control characters, so a line feed in them cannot add a
// line of its own to the reply's headers.
CamRtspRequest camParseRtsp(const std::string& text);
