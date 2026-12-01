// Pairing sensor nodes over ESP-NOW with X25519, so a node gets its own key without a secret crossing the air. The
// messages and the key are in s2o_messages.h and docs/protocol.md ("Pairing a node").
#pragma once
#include "cam_hex.h"
#include <stdint.h>
#include <string>
#include "s2o_x25519.h"
#include "s2o_messages.h"

bool camParseHello(const uint8_t* data, int len, uint8_t& inputs, uint8_t publicKey[S2O_X25519_LEN]);
// nodeKey nullptr while waiting, which leaves the signature zero.
void camHelloAnswer(const uint8_t nodeMac[6], uint8_t state, uint8_t channel, const uint8_t hubPublic[S2O_X25519_LEN], const uint8_t* nodeKey,
                    uint8_t out[S2O_ANSWER_LEN]);
// False when the shared secret is all zeros, which a public key chosen to be weak gives.
bool camNodeKey(const uint8_t hubPrivate[S2O_X25519_LEN], const uint8_t hubPublic[S2O_X25519_LEN], const uint8_t nodePublic[S2O_X25519_LEN],
                uint8_t key[S2O_NODE_KEY_LEN]);
// What a person compares with the node's label: the first 6 bytes of the public key's SHA-1, as "4F2A-91C7-03BD".
std::string camKeyFingerprint(const uint8_t publicKey[S2O_X25519_LEN]);

// pairing.txt in a node's folder: "public=" and "key=" lines in lower-case hex.
std::string camPairingText(const uint8_t publicKey[S2O_X25519_LEN], const uint8_t key[S2O_NODE_KEY_LEN]);
bool camParsePairing(const std::string& text, uint8_t publicKey[S2O_X25519_LEN], uint8_t key[S2O_NODE_KEY_LEN]);
