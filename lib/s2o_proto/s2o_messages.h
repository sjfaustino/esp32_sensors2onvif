// Shared by the hub and the sensor nodes (esp32_sensor_node), so both speak the same messages from one source.
// The ESP-NOW messages between them, as the hub's docs/protocol.md describes them. No heap and no Arduino, so the same code runs on both boards and
// in the PC tests.
//
// Every signed message ends in S2O_SIG_LEN bytes: the first 8 of HMAC-SHA1, keyed with the signing key (a paired node's
// own 20-byte key, or the hub's ESP-NOW key as text), over the node's 6-byte MAC address and then the message before it.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "s2o_sha1.h"
#include "s2o_x25519.h"

const uint8_t S2O_REPORT = 2, S2O_CONFIRMATION = 3, S2O_HELLO = 4, S2O_ANSWER = 5, S2O_INFO = 6, S2O_SEALED = 7, S2O_FIRMWARE_ASK = 8,
              S2O_FIRMWARE_PART = 9, S2O_HARDWARE_ASK = 10, S2O_HARDWARE = 11, S2O_SEALED_AEAD = 12;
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
// Whether the last S2O_SIG_LEN bytes of the len at message are its signature. Every byte is compared, so the time
// taken does not reveal how much matched. An empty key signs nothing.
bool s2oSignatureOk(S2oKey key, const uint8_t mac[6], const uint8_t* message, int len);

// ---- reports, node to hub ----

struct S2oTarget {
  uint16_t distanceCm = S2O_DISTANCE_UNKNOWN;
  uint8_t direction = 0;  // 0 unknown, 1 approaching, 2 moving away, 3 left to right, 4 right to left
};
// 2, input, active, battery, counter (u32), age (u32), fresh (u32), target count, then 3 bytes a target, then the
// signature. fresh is the number from the hub's last confirmation, 0 when the node has none: it shows the report was
// made now, not recorded earlier and played back.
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

// 3, the report's input, active and counter, then what the hub has for the node: its time (seconds since 1970 UTC, 0
// while not set), the report time set on the hub (u32 seconds, 0 for the node's own), the repeat time (u16 seconds, 0
// likewise), the end of a walk test (u32, hub time, 0 for none), flags (1: an update is ready; 2: prove the node is
// there, by reporting again with this fresh number; 4: the hub has other hardware settings for it, see below; 8: it is
// being placed, so report again in S2O_PLACE_EVERY_S, showing the signal on its light; 16: blink, so someone can find
// it; 32: the hub reads the info's extra fields, after its number, and ignores any it does not know; 64: send in ESP-NOW's
// Long Range mode, as set for this node on the hub; 128: the node may move to Long Range by itself while the usual mode
// struggles, as the hub hears both), and the fresh number for its next report. To a node that takes more (its info's
// extras say a second sensor, S2O_INFO_EXTRAS), one more byte of flags (1: send a test alert from the node itself, as
// asked on the hub's page). Then the signature. A node ignores flags it does not know.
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
  bool more = false;  // the second byte of flags goes too, to a node that takes it; a node from before would refuse it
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

// What a node's sensor is, and where it, a tamper switch and a battery are wired: set for each node on the hub's page, so
// one firmware serves every node of a chip. The node says what it runs at the end of its info; when the hub has other
// settings, a confirmation says so (flag 4), the node asks for them (S2O_HARDWARE_ASK: 10, then the signature), and the
// hub answers (S2O_HARDWARE: 11, the settings below, the signature). number is the hub's count of changes to them: the
// node takes only a higher one than it has, so a recording played back cannot set it back.
//   number (u32), sensor (S2oSensorKind), sensor pin, tamper pin, battery pin (each a GPIO, S2O_PIN_NONE for none), cell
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
  // A second sensor, the node's input 3: its kind, S2O_SENSOR_NONE for none, and its pin. Only a node that takes more
  // runs one (S2O_INFO_EXTRAS), and only it is sent these, in the longer settings message.
  uint8_t sensor2 = 0;
  uint8_t sensor2Pin = S2O_PIN_NONE;
  bool operator==(const S2oHardware& o) const {
    return number == o.number && sensor == o.sensor && sensorPin == o.sensorPin && tamperPin == o.tamperPin && batteryPin == o.batteryPin &&
           cell == o.cell && sensor2 == o.sensor2 && sensor2Pin == o.sensor2Pin;
  }
};
const uint8_t S2O_SENSOR_NONE = 0;
const int S2O_HARDWARE_FIELDS = 9;
const int S2O_HARDWARE_BODY = 1 + S2O_HARDWARE_FIELDS, S2O_HARDWARE_BODY_MORE = S2O_HARDWARE_BODY + 2;
const int S2O_HARDWARE_LEN = S2O_HARDWARE_BODY + S2O_SIG_LEN, S2O_HARDWARE_LEN_MORE = S2O_HARDWARE_BODY_MORE + S2O_SIG_LEN;
const int S2O_HARDWARE_ASK_LEN = 1 + S2O_SIG_LEN;
void s2oHardwareAsk(S2oKey key, const uint8_t nodeMac[6], uint8_t out[S2O_HARDWARE_ASK_LEN]);
// Its length. more: with the second sensor after the rest, for a node that takes more; never to one from before, which
// would refuse it.
int s2oHardwareMessage(S2oKey key, const uint8_t nodeMac[6], const S2oHardware& hw, uint8_t out[S2O_HARDWARE_LEN_MORE], bool more = false);
// The settings in a hardware message without its signature, which is the caller's to check; false for one that is not,
// or names a sensor or cell this code does not know.
bool s2oReadHardware(const uint8_t* body, int len, S2oHardware& out);
// The chips the nodes run on, as their firmware headers name them.
const uint16_t S2O_CHIP_ESP32 = 0, S2O_CHIP_ESP32C3 = 5, S2O_CHIP_ESP32S3 = 9, S2O_CHIP_ESP32C6 = 13;
// Whether a pin can wake this chip from deep sleep, as the sensor and the tamper switch must: GPIO 0 to 7 on an
// ESP32-C6; 0 to 5 on an ESP32-C3, but not 2, which it reads as it starts; the RTC pins of a classic ESP32 but 0, its
// BOOT button. Any pin below 49 on a chip not known here.
bool s2oPinWakes(uint16_t chip, uint8_t pin);
// Whether a pin can read the battery while Wi-Fi runs: an ADC1 pin.
bool s2oPinReadsBattery(uint16_t chip, uint8_t pin);
// Whether these settings can work on this chip: a sensor pin that wakes it, a tamper pin that does too or none, a
// battery pin that reads or none, with a cell only with a pin, no pin used twice, and on a classic ESP32, which wakes
// on all its pins the same way, a sensor whose output goes high when there is a tamper switch. why says what is not.
bool s2oHardwareValid(const S2oHardware& hw, uint16_t chip, const char** why);

// ---- node info, node to hub ----

// 6, report time (u32), flags (1: saving its battery; 2: sending in Long Range), why it last restarted, restarts (u16), how long the last alert
// took in ms (u16), chip (u16), the update it refused (u32), then its sensor's kind and firmware version, each as a
// length and printable text of up to S2O_TEXT_MAX; optionally its hardware, the hub's number and the extras below. Then
// the signature. Not confirmed.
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
  bool longRange = false;  // flag 2, only once the hub asked for it: a hub from before would refuse the info
  uint8_t restart = S2O_RESTART_UNKNOWN;
  uint16_t restarts = 0;
  uint16_t responseMs = S2O_RESPONSE_UNKNOWN;
  uint16_t chip = S2O_CHIP_UNKNOWN;
  uint32_t refused = 0;
  char sensor[S2O_TEXT_MAX + 1] = "";
  char version[S2O_TEXT_MAX + 1] = "";
  bool hasHardware = false;  // a node from before hardware settings says nothing of them
  S2oHardware hardware;      // what it runs: at the end, after the texts
  // The number from the hub's last confirmation, after the hardware, so a recording of the info cannot be played back
  // later. Only with the hardware; a node from before says neither.
  bool hasFresh = false;
  uint32_t fresh = 0;
  // The extras, after the number, only to a hub that says it reads them (S2oForNode::readsExtras): a hub from before
  // refuses info longer than it knows. Such a hub ignores anything after the extras it knows, so later ones need no flag.
  //   sends (u8): how many times it sent its last alert before the hub confirmed it, through every wake that took; 1 when
  //     the first arrived, 0 for none yet
  //   lost (u16): alerts it held unconfirmed when it lost power, since it was set up, which the hub never got
  //   its second sensor's kind and pin (u8 each), as it runs them; saying them says the node takes more: the
  //     confirmation's second byte of flags, and the longer hardware settings
  bool hasExtras = false;
  uint8_t sends = 0;
  uint16_t lost = 0;
  bool takesMore = false;  // the extras said the second sensor, which the info's hardware then holds
};
const int S2O_INFO_EXTRAS = 5, S2O_INFO_EXTRAS_FIRST = 3;  // and those of the firmware before the second sensor
const int S2O_INFO_HEAD = 17;
const int S2O_INFO_MAX = S2O_INFO_HEAD + 2 * (1 + S2O_TEXT_MAX) + S2O_HARDWARE_FIELDS + 4 + S2O_INFO_EXTRAS + S2O_SIG_LEN;
// Copies text into a field, cut to S2O_TEXT_MAX, with anything not printable ASCII made '?', so the rest still arrives.
void s2oSetText(char out[S2O_TEXT_MAX + 1], const char* text);
int s2oInfoBody(const S2oInfo& info, uint8_t* out);
bool s2oReadInfo(const uint8_t* body, int len, S2oInfo& out);  // false for a text that is not printable ASCII

// ---- pairing ----

// Hello, node to hub: 4, the number of inputs (1 to 16), the node's X25519 public key. Answer, hub to node: 5, the state
// (0 waiting for approval, 1 paired), the hub's Wi-Fi channel, the hub's public key, then when paired the signature with
// the node's key, while waiting 8 zeros.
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
// The node's key: HMAC-SHA1, keyed with the X25519 secret of own private key and the other's public key, over
// "sensors2onvif node key", the hub's public key and the node's. False when that secret is all zeros, as a public key
// chosen to be weak gives.
bool s2oNodeKey(const uint8_t ownPrivate[S2O_X25519_LEN], const uint8_t otherPublic[S2O_X25519_LEN], const uint8_t hubPublic[S2O_X25519_LEN],
                const uint8_t nodePublic[S2O_X25519_LEN], uint8_t key[S2O_NODE_KEY_LEN]);
// What a person compares with the node's label: the first 6 bytes of the public key's SHA-1, as "4F2A-91C7-03BD".
void s2oFingerprint(const uint8_t publicKey[S2O_X25519_LEN], char out[15]);
// The same with 8 bytes, as "4F2A-91C7-03BD-5E77": the short one is its start, so an older label still matches. 48 bits
// can be matched by a key made for it in some days of computing; 64 cannot.
void s2oFingerprintLong(const uint8_t publicKey[S2O_X25519_LEN], char out[20]);

// ---- sealed messages ----

// What a paired node and the hub say to each other is sealed: no one listening can read it, nor change it unnoticed.
// 12, a number its sender never uses twice with one key (u32), the message inside without its signature encrypted with
// XChaCha20, then its 16-byte Poly1305 tag (Monocypher's crypto_aead_lock). The key is BLAKE2b, keyed with the signing
// key, of "sensors2onvif aead v1"; the nonce the direction (0 to the hub, 1 from it) and the number, then zeros; and the
// tag also covers the node's MAC address and the 5 bytes before the encrypted part, so a message cannot pass for
// another node's.
//
// Before, sealed messages were 7, the number, the message XORed with a stream of HMAC-SHA1 blocks, and an 8-byte HMAC-SHA1
// signature. A node on such firmware is still read, and answered as it wrote, by the hub until every node runs this.
const int S2O_SEALED_HEAD = 5;  // the type and the number
const int S2O_SEALED_TAG = 16;
// What sealing adds to a message and its signature, at most: the head, and a tag 8 bytes longer than a signature.
const int S2O_SEALED_EXTRA = S2O_SEALED_HEAD + S2O_SEALED_TAG - S2O_SIG_LEN;
const int S2O_SEALED_MAX_INNER = 120;
// The sealed form of inner, which has no signature: its length, S2O_SEALED_HEAD + innerLen + S2O_SEALED_TAG.
int s2oSeal(S2oKey key, const uint8_t nodeMac[6], uint32_t number, const uint8_t* inner, int innerLen, bool fromHub, uint8_t* out);
// The same in the old form, 7, for the hub to answer a node from before: S2O_SEALED_HEAD + innerLen + S2O_SIG_LEN.
int s2oSealOld(S2oKey key, const uint8_t nodeMac[6], uint32_t number, const uint8_t* inner, int innerLen, bool fromHub, uint8_t* out);
// The message inside, without a signature, into out, from either form: its length, 0 for something that is not a sealed
// message or does not fit, -1 for one that is not genuine. old says which form it was.
int s2oOpen(S2oKey key, const uint8_t nodeMac[6], const uint8_t* data, int len, bool fromHub, uint8_t* out, int outMax, bool* old = nullptr);

// ---- firmware updates ----

// Ask, node to hub: 8, the update's number (0 when not known yet), the offset or S2O_DESCRIBE, then from a node that can
// take bigger parts the most it takes in one (u16), then the signature. Part, hub to node: 9, the number, the size, the
// offset, up to S2O_PART_MAX bytes of the file, or as many as the ask said up to S2O_PART_BIG_MAX, or for a description
// its version, then the signature. The hub answers an ask with up to S2O_WINDOW parts. ESP-NOW from IDF 5.4 on carries
// up to 1470 bytes, so a part of S2O_PART_BIG_MAX fits; a node from before takes no more than 250. A hub from before
// the bigger ask does not answer it, so a node asks the short way once it goes unanswered.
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
