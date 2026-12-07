// The ESP-NOW messages between the hub and the sensor nodes (docs/protocol.md), shared by both. No heap and no Arduino,
// so it runs on both boards and in the PC tests.
//
// A signed message ends in S2O_SIG_LEN bytes: the first 8 of HMAC-SHA1, keyed with a paired node's 20-byte key or the
// shared ESP-NOW key, over the node's MAC address and then the message.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "s2o_sha1.h"
#include "s2o_x25519.h"

// 7 was an older sealed form, no longer taken: not to be used again.
const uint8_t S2O_REPORT = 2, S2O_CONFIRMATION = 3, S2O_HELLO = 4, S2O_ANSWER = 5, S2O_INFO = 6, S2O_FIRMWARE_ASK = 8, S2O_FIRMWARE_PART = 9,
              S2O_HARDWARE_ASK = 10, S2O_HARDWARE = 11, S2O_SEALED_AEAD = 12;
const int S2O_SIG_LEN = 8;
const int S2O_NODE_KEY_LEN = 20;
const uint32_t S2O_AGE_UNKNOWN = 0xFFFFFFFFu;
const uint8_t S2O_BATTERY_UNKNOWN = 0xFF;
const uint16_t S2O_DISTANCE_UNKNOWN = 0xFFFF, S2O_RESPONSE_UNKNOWN = 0xFFFF, S2O_CHIP_UNKNOWN = 0xFFFF;
const int S2O_MAX_TARGETS = 3, S2O_DIRECTIONS = 5;
const int S2O_TEXT_MAX = 24;
const int S2O_MAX_INPUTS = 16;

// The key a message is signed with.
struct S2oKey {
  const uint8_t* data;
  size_t len;
};

// The signature of len bytes, sent by or to the node with this MAC address.
void s2oSign(S2oKey key, const uint8_t mac[6], const uint8_t* data, int len, uint8_t out[S2O_SIG_LEN]);
// Signs the len bytes at message in place: their signature follows them. Returns the length with it.
int s2oAddSignature(S2oKey key, const uint8_t mac[6], uint8_t* message, int len);
// Whether the last S2O_SIG_LEN bytes are the signature, in constant time. An empty key signs nothing.
bool s2oSignatureOk(S2oKey key, const uint8_t mac[6], const uint8_t* message, int len);

// ---- reports, node to hub ----

struct S2oTarget {
  uint16_t distanceCm = S2O_DISTANCE_UNKNOWN;
  uint8_t direction = 0;  // 0 unknown, 1 approaching, 2 moving away, 3 left to right, 4 right to left
};
// 2, input, active, battery, counter (u32), age (u32), fresh (u32), target count, 3 bytes a target, the signature.
// fresh echoes the hub's last confirmation (0 for none), showing the report is not played back.
struct S2oReport {
  uint8_t input = 1;  // 1 to 255
  bool active = false;
  uint8_t battery = S2O_BATTERY_UNKNOWN;  // percent; above 100 is unknown
  uint32_t counter = 0;                   // a new number for each new report; the same again for a resend
  uint32_t age = 0;                       // seconds since it happened; 0 when live
  uint32_t fresh = 0;
  uint8_t targetCount = 0;
  S2oTarget targets[S2O_MAX_TARGETS];
};
const int S2O_REPORT_HEAD = 17;
const int S2O_REPORT_MAX = S2O_REPORT_HEAD + 3 * S2O_MAX_TARGETS + S2O_SIG_LEN;
int s2oReportBody(const S2oReport& r, uint8_t* out);  // its length, without the signature
// body is the message without its signature.
bool s2oReadReport(const uint8_t* body, int len, S2oReport& out);

// ---- confirmations, hub to node ----

// 3, the report's input, active and counter, then: hub time (u32 UTC, 0 unset), report time (u32 s, 0 the node's own),
// repeat time (u16 s, 0 likewise), walk test end (u32 hub time, 0 none), flags, the fresh number for the next report,
// and to a node that takes more one more byte of flags; then the signature. Unknown flags are ignored.
//   flags: 1 update ready; 2 prove presence with this fresh number; 4 other hardware settings; 8 being placed, report
//   every S2O_PLACE_EVERY_S showing the signal; 16 blink; 32 the hub reads info extras; 64 send in Long Range; 128 may
//   move to Long Range by itself.
//   second byte: 1 send a test alert from the node.
struct S2oForNode {
  uint32_t hubTime = 0;
  uint32_t everyS = 0;
  uint16_t repeatS = 0;
  uint32_t walkUntil = 0;
  bool update = false;
  bool prove = false;
  bool hardware = false;
  bool place = false;
  bool find = false;
  bool readsExtras = false;
  bool longRange = false;
  bool longRangeAllowed = false;
  uint32_t fresh = 0;
  bool more = false;  // send the second byte of flags; older nodes refuse it
  bool testAlert = false;
};
const uint32_t S2O_PLACE_EVERY_S = 2;
const int S2O_CONFIRMATION_BODY = 26, S2O_CONFIRMATION_BODY_MAX = S2O_CONFIRMATION_BODY + 1;
const int S2O_CONFIRMATION_LEN = S2O_CONFIRMATION_BODY + S2O_SIG_LEN, S2O_CONFIRMATION_LEN_MAX = S2O_CONFIRMATION_BODY_MAX + S2O_SIG_LEN;
// Its length: S2O_CONFIRMATION_BODY, one more with forNode.more.
int s2oConfirmationBody(const S2oReport& r, const S2oForNode& forNode, uint8_t out[S2O_CONFIRMATION_BODY_MAX]);
// True when body is a confirmation of exactly this report; forNode gets what came with it.
bool s2oReadConfirmation(const uint8_t* body, int len, const S2oReport& r, S2oForNode& forNode);

// ---- the node's hardware ----

// A node's sensor kind and wiring, set on the hub's page so one firmware serves every node of a chip. The node says what
// it runs in its info; when the hub differs, a confirmation says so (flag 4), the node asks (S2O_HARDWARE_ASK: 10, the
// signature) and the hub answers (S2O_HARDWARE: 11, the fields below, the signature). The node takes only a higher
// number than it has, so a replay cannot set it back.
//   number (u32), sensor (S2oSensorKind), sensor pin, tamper pin, battery pin (GPIO or S2O_PIN_NONE), cell
// then to a node that takes more the second sensor and its pin, and to one that takes solar too, the solar charger's
// CHRG and DONE outputs and the panel's voltage divider (GPIOs or S2O_PIN_NONE).
enum S2oSensorKind : uint8_t {
  S2O_SENSOR_GENERIC_HIGH = 1,  // any output that goes high while it detects
  S2O_SENSOR_GENERIC_LOW,       // any output that goes low
  S2O_SENSOR_RCWL0516,          // microwave radar
  S2O_SENSOR_HC_SR501,          // passive infrared
  S2O_SENSOR_LD2410,            // 24 GHz radar
  S2O_SENSOR_KINDS
};
enum S2oCell : uint8_t {
  S2O_CELL_NONE,     // no battery reading: mains power, or no divider wired
  S2O_CELL_LITHIUM,  // a lithium-ion or lithium-polymer cell, through a divider of two equal resistors
  S2O_CELL_LIFEPO4,  // a lithium iron phosphate cell, likewise
  S2O_CELL_KINDS
};
const uint8_t S2O_PIN_NONE = 0xFF;
struct S2oHardware {
  uint32_t number = 0;  // 0: never set on the hub, the node's own defaults
  uint8_t sensor = S2O_SENSOR_GENERIC_HIGH;
  uint8_t sensorPin = S2O_PIN_NONE;
  uint8_t tamperPin = S2O_PIN_NONE;
  uint8_t batteryPin = S2O_PIN_NONE;
  uint8_t cell = S2O_CELL_NONE;
  // A second sensor (input 3), S2O_SENSOR_NONE for none: only to a node that takes more, in the longer message.
  uint8_t sensor2 = 0;
  uint8_t sensor2Pin = S2O_PIN_NONE;
  // A solar charger's outputs, both open-drain and low while so: CHRG while it charges, DONE once full (as a CN3791's),
  // read with the chip's pull-up; and the panel's voltage through a divider of 2:1 (the upper resistor twice the
  // lower), read as the battery's is. Only to a node that takes solar, in the longest message.
  uint8_t chargePin = S2O_PIN_NONE;
  uint8_t fullPin = S2O_PIN_NONE;
  uint8_t panelPin = S2O_PIN_NONE;
  bool operator==(const S2oHardware& o) const {
    return number == o.number && sensor == o.sensor && sensorPin == o.sensorPin && tamperPin == o.tamperPin && batteryPin == o.batteryPin &&
           cell == o.cell && sensor2 == o.sensor2 && sensor2Pin == o.sensor2Pin && chargePin == o.chargePin && fullPin == o.fullPin &&
           panelPin == o.panelPin;
  }
};
const uint8_t S2O_SENSOR_NONE = 0;
const int S2O_HARDWARE_FIELDS = 9;
const int S2O_HARDWARE_BODY = 1 + S2O_HARDWARE_FIELDS, S2O_HARDWARE_BODY_MORE = S2O_HARDWARE_BODY + 2,
          S2O_HARDWARE_BODY_SOLAR = S2O_HARDWARE_BODY_MORE + 3;
const int S2O_HARDWARE_LEN = S2O_HARDWARE_BODY + S2O_SIG_LEN, S2O_HARDWARE_LEN_MORE = S2O_HARDWARE_BODY_MORE + S2O_SIG_LEN,
          S2O_HARDWARE_LEN_SOLAR = S2O_HARDWARE_BODY_SOLAR + S2O_SIG_LEN;
const int S2O_HARDWARE_ASK_LEN = 1 + S2O_SIG_LEN;
void s2oHardwareAsk(S2oKey key, const uint8_t nodeMac[6], uint8_t out[S2O_HARDWARE_ASK_LEN]);
// Its length. more: with the second sensor, only for a node that takes more; solar: with the solar pins too, only for
// a node that takes solar.
int s2oHardwareMessage(S2oKey key, const uint8_t nodeMac[6], const S2oHardware& hw, uint8_t out[S2O_HARDWARE_LEN_SOLAR], bool more = false,
                       bool solar = false);
// The settings, without checking the signature; false for an unknown sensor or cell.
bool s2oReadHardware(const uint8_t* body, int len, S2oHardware& out);
// The chips the nodes run on, as their firmware headers name them.
const uint16_t S2O_CHIP_ESP32 = 0, S2O_CHIP_ESP32C3 = 5, S2O_CHIP_ESP32S3 = 9, S2O_CHIP_ESP32C6 = 13;
// Whether a pin can wake the chip from deep sleep: C6 0-7; C3 0-5 but 2 (strapping); ESP32 RTC pins but 0 (BOOT);
// any below 49 on an unknown chip.
bool s2oPinWakes(uint16_t chip, uint8_t pin);
// Whether a pin can read the battery while Wi-Fi runs: an ADC1 pin.
bool s2oPinReadsBattery(uint16_t chip, uint8_t pin);
// Whether a pin can read a charger's output: one with a pull-up, not the flash's.
bool s2oPinReadsCharger(uint16_t chip, uint8_t pin);
// Whether these settings work on this chip: waking sensor and tamper pins, an ADC1 battery pin with its cell, charger
// pins with pull-ups and an ADC1 panel pin, all with a battery, no pin twice, and on a classic ESP32 with a tamper
// switch an active-high sensor (it wakes on all pins alike). why says not.
bool s2oHardwareValid(const S2oHardware& hw, uint16_t chip, const char** why);

// ---- node info, node to hub ----

// 6, report time (u32), flags (1 saving battery, 2 in Long Range), restart reason, restarts (u16), last alert's ms (u16),
// chip (u16), refused update (u32), sensor kind and firmware version (length + printable text up to S2O_TEXT_MAX);
// optionally its hardware, the hub's number and the extras below; the signature. Not confirmed.
enum S2oRestart {
  S2O_RESTART_UNKNOWN,
  S2O_RESTART_POWER,
  S2O_RESTART_BUTTON,
  S2O_RESTART_SOFTWARE,
  S2O_RESTART_CRASH,
  S2O_RESTART_WATCHDOG,
  S2O_RESTART_BROWNOUT,
  S2O_RESTART_KINDS
};
struct S2oInfo {
  uint32_t everyS = 0;
  bool saving = false;
  bool longRange = false;  // flag 2, only once the hub asked for it
  uint8_t restart = S2O_RESTART_UNKNOWN;
  uint16_t restarts = 0;
  uint16_t responseMs = S2O_RESPONSE_UNKNOWN;
  uint16_t chip = S2O_CHIP_UNKNOWN;
  uint32_t refused = 0;
  char sensor[S2O_TEXT_MAX + 1] = "";
  char version[S2O_TEXT_MAX + 1] = "";
  bool hasHardware = false;
  S2oHardware hardware;  // what it runs: at the end, after the texts
  // The hub's last number, after the hardware (only with it), so the info cannot be played back.
  bool hasFresh = false;
  uint32_t fresh = 0;
  // The extras, after the number, only to a hub that reads them (S2oForNode::readsExtras), which ignores any it does not
  // know:
  //   sends (u8): sends its last alert took until confirmed (1 first time, 0 none yet)
  //   lost (u16): unconfirmed alerts lost to power cuts since setup
  //   second sensor's kind and pin (u8 each): their presence says the node takes more
  //   battery millivolts (u16, 0 unknown), charging (S2oCharge), panel millivolts (u16, 0 unknown), and the charger's
  //   CHRG, DONE and panel pins it runs (u8 each): their presence says the node takes solar
  bool hasExtras = false;
  uint8_t sends = 0;
  uint16_t lost = 0;
  bool takesMore = false;   // the extras said the second sensor, which the info's hardware then holds
  bool takesSolar = false;  // the extras said the solar fields, and the info's hardware then holds the solar pins
  uint16_t millivolts = 0;
  uint8_t charge = 0;  // S2oCharge
  uint16_t panelMillivolts = 0;
};
// A solar charger's state, from its CHRG and DONE outputs: unknown without them wired.
enum S2oCharge : uint8_t { S2O_CHARGE_UNKNOWN, S2O_CHARGE_OFF, S2O_CHARGE_ON, S2O_CHARGE_FULL, S2O_CHARGE_KINDS };
// With the solar fields, with the second sensor, and with neither.
const int S2O_INFO_EXTRAS_SOLAR = 13, S2O_INFO_EXTRAS = 5, S2O_INFO_EXTRAS_FIRST = 3;
const int S2O_INFO_HEAD = 17;
const int S2O_INFO_MAX = S2O_INFO_HEAD + 2 * (1 + S2O_TEXT_MAX) + S2O_HARDWARE_FIELDS + 4 + S2O_INFO_EXTRAS_SOLAR + S2O_SIG_LEN;
// Copies text into a field, cut to S2O_TEXT_MAX, non-printable bytes made '?'.
void s2oSetText(char out[S2O_TEXT_MAX + 1], const char* text);
int s2oInfoBody(const S2oInfo& info, uint8_t* out);
bool s2oReadInfo(const uint8_t* body, int len, S2oInfo& out);  // false for a text that is not printable ASCII

// ---- pairing ----

// Hello, node to hub: 4, inputs (1 to 16), the node's X25519 public key. Answer: 5, state (0 waiting, 1 paired), the
// hub's Wi-Fi channel and public key, then the signature with the node's key when paired, else 8 zeros.
const int S2O_HELLO_LEN = 2 + S2O_X25519_LEN;
const int S2O_ANSWER_BODY = 3 + S2O_X25519_LEN;
const int S2O_ANSWER_LEN = S2O_ANSWER_BODY + S2O_SIG_LEN;
const uint8_t S2O_WAITING = 0, S2O_PAIRED = 1;
void s2oHello(uint8_t inputs, const uint8_t nodePublic[S2O_X25519_LEN], uint8_t out[S2O_HELLO_LEN]);
bool s2oReadHello(const uint8_t* data, int len, uint8_t& inputs, uint8_t nodePublic[S2O_X25519_LEN]);
void s2oAnswer(const uint8_t nodeMac[6], uint8_t state, uint8_t channel, const uint8_t hubPublic[S2O_X25519_LEN], const uint8_t* nodeKey,
               uint8_t out[S2O_ANSWER_LEN]);
// The signature, when paired, is the caller's to check, with the key it works out from the hub's public key.
bool s2oReadAnswer(const uint8_t* data, int len, uint8_t& state, uint8_t& channel, uint8_t hubPublic[S2O_X25519_LEN]);
// The node's key: HMAC-SHA1 keyed with the X25519 shared secret, over "sensors2onvif node key", the hub's public key and
// the node's. False for an all-zero secret (a weak public key).
bool s2oNodeKey(const uint8_t ownPrivate[S2O_X25519_LEN], const uint8_t otherPublic[S2O_X25519_LEN], const uint8_t hubPublic[S2O_X25519_LEN],
                const uint8_t nodePublic[S2O_X25519_LEN], uint8_t key[S2O_NODE_KEY_LEN]);
// For the node's label: the first 6 bytes of the public key's SHA-1, as "4F2A-91C7-03BD".
void s2oFingerprint(const uint8_t publicKey[S2O_X25519_LEN], char out[15]);
// 8 bytes, "4F2A-91C7-03BD-5E77", which starts with the short one: 48 bits can be brute-forced in days, 64 cannot.
void s2oFingerprintLong(const uint8_t publicKey[S2O_X25519_LEN], char out[20]);

// ---- sealed messages ----

// A paired node and the hub seal their messages: 12, a number never reused under one key (u32), the unsigned message
// encrypted with XChaCha20, then its Poly1305 tag (crypto_aead_lock). The key is BLAKE2b of "sensors2onvif aead v1",
// keyed with the signing key; the nonce is the direction (0 to the hub, 1 from it) and the number, then zeros; the tag
// also covers the node's MAC and the 5-byte head, so a message cannot pass for another node's.
const int S2O_SEALED_HEAD = 5;  // the type and the number
const int S2O_SEALED_TAG = 16;
// What sealing adds to a message and its signature, at most: the head, and a tag 8 bytes longer than a signature.
const int S2O_SEALED_EXTRA = S2O_SEALED_HEAD + S2O_SEALED_TAG - S2O_SIG_LEN;
const int S2O_SEALED_MAX_INNER = 120;
// The sealed form of inner, which has no signature: its length, S2O_SEALED_HEAD + innerLen + S2O_SEALED_TAG.
int s2oSeal(S2oKey key, const uint8_t nodeMac[6], uint32_t number, const uint8_t* inner, int innerLen, bool fromHub, uint8_t* out);
// The unsigned message inside: its length, 0 for one not sealed or too big, -1 for one not genuine.
int s2oOpen(S2oKey key, const uint8_t nodeMac[6], const uint8_t* data, int len, bool fromHub, uint8_t* out, int outMax);

// ---- firmware updates ----

// Ask, node to hub: 8, the update's number (0 unknown), the offset or S2O_DESCRIBE, optionally the largest part it takes
// (u16), the signature. Part: 9, the number, size, offset, up to S2O_PART_MAX bytes (or as asked, up to
// S2O_PART_BIG_MAX, which ESP-NOW v2 carries), or for a description the version; the signature. Up to S2O_WINDOW parts
// answer an ask. A node falls back to the short ask when the long one goes unanswered.
const uint32_t S2O_DESCRIBE = 0xFFFFFFFFu;
const int S2O_ASK_LEN = 9 + S2O_SIG_LEN;
const int S2O_ASK_BIG_LEN = 11 + S2O_SIG_LEN;
const int S2O_PART_HEAD = 13;
const int S2O_PART_MAX = 200;
const int S2O_PART_BIG_MAX = 1440;
const int S2O_PART_LEN_MAX = S2O_PART_HEAD + S2O_PART_MAX + S2O_SIG_LEN;
const int S2O_PART_LEN_BIG = S2O_PART_HEAD + S2O_PART_BIG_MAX + S2O_SIG_LEN;
const int S2O_WINDOW = 4;
void s2oAsk(S2oKey key, const uint8_t nodeMac[6], uint32_t image, uint32_t offset, uint8_t out[S2O_ASK_LEN]);
// The same, saying the most it takes in a part.
void s2oAskBig(S2oKey key, const uint8_t nodeMac[6], uint32_t image, uint32_t offset, uint16_t partMax, uint8_t out[S2O_ASK_BIG_LEN]);
// Either form; partMax is S2O_PART_MAX for the short one. The signature is the caller's to check.
bool s2oReadAsk(const uint8_t* data, int len, uint32_t& image, uint32_t& offset, uint16_t* partMax = nullptr);
// Its length. out has room for S2O_PART_HEAD + partLen + S2O_SIG_LEN; partLen is cut to S2O_PART_BIG_MAX.
int s2oPart(S2oKey key, const uint8_t nodeMac[6], uint32_t image, uint32_t size, uint32_t offset, const uint8_t* part, int partLen, uint8_t* out);
struct S2oPart {
  uint32_t image = 0, size = 0, offset = 0;
  const uint8_t* data = nullptr;  // into the message
  int len = 0;
};
bool s2oReadPart(const uint8_t* data, int len, S2oPart& out);  // likewise; up to S2O_PART_BIG_MAX bytes

// The node's firmware holds this text followed by its version, which is how the hub learns the version of a file.
#define S2O_NODE_IMAGE_MARK "sensors2onvif-node-version="
