#include "cam_pairing.h"
#include <stdio.h>
#include <string.h>
#include "cam_auth.h"
#include "cam_rtp.h"
#include "cam_sensors.h"
#include "s2o_messages.h"

// The messages themselves are in the library shared with the nodes.
bool camParseHello(const uint8_t* d, int len, uint8_t& inputs, uint8_t publicKey[S2O_X25519_LEN]) { return s2oReadHello(d, len, inputs, publicKey); }

void camHelloAnswer(const uint8_t nodeMac[6], uint8_t state, uint8_t channel, const uint8_t hubPublic[S2O_X25519_LEN], const uint8_t* nodeKey,
                    uint8_t out[S2O_ANSWER_LEN]) {
  s2oAnswer(nodeMac, state, channel, hubPublic, nodeKey, out);
}

bool camNodeKey(const uint8_t hubPrivate[S2O_X25519_LEN], const uint8_t hubPublic[S2O_X25519_LEN], const uint8_t nodePublic[S2O_X25519_LEN],
                uint8_t key[S2O_NODE_KEY_LEN]) {
  return s2oNodeKey(hubPrivate, nodePublic, hubPublic, nodePublic, key);
}

std::string camKeyFingerprint(const uint8_t publicKey[S2O_X25519_LEN]) {
  char out[20];
  s2oFingerprintLong(publicKey, out);
  return out;
}

std::string camPairingText(const uint8_t publicKey[S2O_X25519_LEN], const uint8_t key[S2O_NODE_KEY_LEN]) {
  return "public=" + camHex(publicKey, S2O_X25519_LEN) + "\nkey=" + camHex(key, S2O_NODE_KEY_LEN) + "\n";
}

bool camParsePairing(const std::string& text, uint8_t publicKey[S2O_X25519_LEN], uint8_t key[S2O_NODE_KEY_LEN]) {
  bool havePublic = false, haveKey = false;
  bool ok = camKeyLines(text, [&](const std::string& k, const std::string& value) {
    if (k == "public")
      havePublic = camParseHex(value, publicKey, S2O_X25519_LEN);
    else if (k == "key")
      haveKey = camParseHex(value, key, S2O_NODE_KEY_LEN);
    else
      return false;
    return true;
  });
  return ok && havePublic && haveKey;
}
