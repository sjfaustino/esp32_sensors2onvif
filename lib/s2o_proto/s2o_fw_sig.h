// The signature on a firmware update. The hub takes a network update only when signed with the project's key, so its
// password alone cannot install other firmware; a node checks its own update likewise. A cable still can.
//
// A signed file is the image, then a trailer of S2O_FW_TRAILER bytes: the Ed25519 signature (64), then "S2OSIG1\n". It
// signs a 16-byte context (S2O_FW_SIG_CONTEXT for the hub, S2O_FW_NODE_CONTEXT for a node, so neither passes for the
// other) and the image's SHA-512, hashed as it arrives. tools/sign_firmware.py makes it (--node for a node's).
//
// The signed part ends with the release number, so an older firmware is refused: S2O_FW_RELEASE_LEN bytes, the number
// (u32 little-endian, major * 1000000 + minor * 1000 + patch, tools/version.py), then "S2OREL1\n".
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <string>

#include "monocypher-ed25519.h"

static const size_t S2O_FW_SIG_LEN = 64;
static const size_t S2O_FW_TRAILER = S2O_FW_SIG_LEN + 8;
static const char S2O_FW_MAGIC[] = "S2OSIG1\n";                 // 8 bytes, without the terminating zero
static const char S2O_FW_SIG_CONTEXT[] = "s2o firmware v1\n";   // the hub's: 16 bytes, without the terminating zero
static const char S2O_FW_NODE_CONTEXT[] = "s2o nodefirm v1\n";  // a node's
static const size_t S2O_FW_RELEASE_LEN = 12;
static const char S2O_FW_RELEASE_MAGIC[] = "S2OREL1\n";  // 8 bytes, without the terminating zero

// Takes a signed file in pieces of any size, says which bytes of each are the image, and checks the signature at the end.
class S2oFirmwareSig {
 public:
  // total is the size of the whole file; false when it is too short to hold a trailer.
  bool begin(size_t total);
  // Takes the next n bytes and returns how many of them, from the start, belong to the image; the rest are the trailer's.
  size_t take(const uint8_t* data, size_t n);
  // Whether the whole file is in, its trailer well formed, and the signature good for this key and context.
  bool good(const uint8_t publicKey[32], const char* context = S2O_FW_SIG_CONTEXT);
  // The release number, -1 for none. Trust it only after good().
  int64_t release() const;

 private:
  crypto_sha512_ctx hash_;
  size_t imageLeft_ = 0;
  size_t trailerGot_ = 0;
  bool started_ = false;
  uint8_t trailer_[S2O_FW_TRAILER];
  uint8_t tail_[S2O_FW_RELEASE_LEN] = {};  // the last bytes of the signed part, where the release number is
  size_t tailGot_ = 0;
};

// The 32 bytes of a key written as 64 hex digits; false for anything else.
bool s2oFirmwareKey(const std::string& hex, uint8_t out[32]);
