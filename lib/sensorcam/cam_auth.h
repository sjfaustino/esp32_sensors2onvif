// Password checks for ONVIF (WS-Security) and RTSP (Digest and Basic).
#pragma once
#include <stdint.h>
#include <string>
#include "cam_timing.h"
#include "s2o_sha1.h"

std::string camSha1(const std::string& data);                              // the raw 20 bytes
std::string camHmacSha1(const std::string& key, const std::string& data);  // the raw 20 bytes

// SHA-1 and HMAC-SHA1 from the shared library, without the heap, so an alert can be checked when memory has run out.
using CamSha1 = S2oSha1;
inline void camHmacSha1(const uint8_t* key, size_t keyLen, const uint8_t* a, size_t aLen, const uint8_t* b, size_t bLen, uint8_t out[20]) {
  s2oHmacSha1(key, keyLen, a, aLen, b, bLen, out);
}
std::string camMd5Hex(const std::string& data);  // lowercase hex
std::string camBase64Decode(const std::string& text);

// True when the SOAP request carries a UsernameToken for this user and password, as a digest or as plain text.
bool camWsseValid(const std::string& soapBody, const std::string& user, const std::string& password);

// One value from an Authorization header, such as response in: Digest username="a", response="b"
std::string camAuthParam(const std::string& header, const char* name);
bool camDigestValid(const std::string& authorization, const std::string& method, const std::string& user, const std::string& password,
                    const std::string& realm, const std::string& nonce);
bool camBasicValid(const std::string& authorization, const std::string& user, const std::string& password);

// ---- the web pages' login: HTTP Digest ----
//
// RFC 7616 Digest, MD5, qop=auth, so the password never crosses the network. A nonce is stateless: a number, its time
// and an HMAC of both under a secret drawn at each start. Expired (CAM_DIGEST_NONCE_MS) or from before a restart, it is
// answered as stale, which browsers renew silently. Each nonce in use remembers its request counts (nc) against replay;
// it gets that slot only after the right password, and one pushed out of the table is stale for good.
enum CamDigestResult {
  CAM_DIGEST_NONE,  // no Digest login: not a wrong password
  CAM_DIGEST_OK,
  CAM_DIGEST_STALE,   // a nonce too old, from before a restart, or pushed out: a new one, and the browser tries again
  CAM_DIGEST_WRONG,   // the wrong user or password, or a login for another request: counted as a wrong password
  CAM_DIGEST_REPLAY,  // a request count this nonce has had: a recording sent again
};
class CamDigestLogin {
 public:
  static const int KEPT = 16;  // nonces in use whose request counts are kept
  void begin(const uint8_t secret[16]);
  // The WWW-Authenticate header's value, with a new nonce; stale says the browser's was, so it renews without asking.
  std::string challenge(uint32_t now, bool stale);
  // target: the request's own, method and URI as the request line has them, which the login must name.
  CamDigestResult check(const std::string& authorization, const std::string& method, const std::string& target, const std::string& user,
                        const std::string& password, uint32_t now);
  static const char REALM[];

 private:
  std::string nonceFor(uint32_t id, uint32_t at) const;
  uint8_t secret_[16] = {0};
  uint32_t nextId_ = 1;
  uint32_t pushedOut_ = 0;  // the highest number of a nonce pushed out: none below it is taken again
  struct Kept {
    bool used = false;
    uint32_t id = 0, highest = 0, usedAt = 0;
    uint64_t seen = 0;  // bit i: count highest - i has been had
  };
  Kept kept_[KEPT];
};

// From the password and a secret on the hub: a snapshot address a client can fetch without logging in.
std::string camSnapshotToken(const std::string& secret, const std::string& password);

// Whether two texts are equal, in a time that does not depend on where they differ.
bool camSameText(const std::string& a, const std::string& b);

// Whether a Host header names this hub: its IP, its name (alone, .local or a router's usual suffix), the setup address,
// or an extra name (comma-separated). An empty header passes, for simple HTTP sensors.
bool camKnownHost(const std::string& hostHeader, const std::string& ip, const std::string& hubName, const std::string& setupHost,
                  const std::string& extraNames);
// Up to 4 names, comma-separated, each of letters, digits, dots and hyphens, not starting or ending with a dot or hyphen.
bool camHostListValid(const std::string& names);

// Wrong passwords per address: ten in a row lock it out for a minute, even with the right password; each later wrong
// one doubles the lock, up to 15 minutes. Kept a day after the last, cleared by a right one: about 100 tries a day at
// most. When the table is full, other addresses share one entry, but the NVR always gets its own, so others' guesses
// never shut it out.
class CamLoginGuard {
 public:
  void protect(uint32_t peer) { protected_ = peer; }  // the NVR's address, 0 for none
  static const int FREE_TRIES = CAM_LOGIN_FREE_TRIES;
  static const uint32_t FIRST_LOCK_MS = CAM_LOGIN_FIRST_LOCK_MS, LONGEST_LOCK_MS = CAM_LOGIN_LONGEST_LOCK_MS, FORGET_MS = CAM_LOGIN_FORGET_MS;
  bool allowed(uint32_t peer, uint32_t now) const;
  void note(uint32_t peer, bool ok, uint32_t now);  // only for logins that offered a password

 private:
  struct Entry {
    uint32_t peer = 0;
    uint16_t failures = 0;
    uint32_t lastAt = 0;
  };
  static const int ENTRIES = 8;  // and after them, the one the other addresses share
  static uint32_t lockMs(uint16_t failures);
  bool kept(const Entry& e, uint32_t now) const { return e.failures && now - e.lastAt < FORGET_MS; }
  int slotFor(uint32_t peer, uint32_t now) const;
  Entry entries_[ENTRIES + 1];
  uint32_t protected_ = 0;
};
