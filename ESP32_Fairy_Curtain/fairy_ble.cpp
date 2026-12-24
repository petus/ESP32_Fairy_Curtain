/**
 * @file    fairy_ble.cpp
 * @brief   Bluetooth LE link to the Hello Fairy curtain (see fairy_ble.h).
 *
 * Library: "NimBLE-Arduino" by h2zero, version 2.x (Library Manager).
 *
 * Packet format (all commands and answers):
 *   AA  cmd  len  payload[len]  checksum      checksum = sum of all previous bytes & 0xFF
 *
 *   AA 00 00 AA                 device info request -> AA 00 len … (≥ 31 B)
 *   AA 01 00 AB                 status request      -> AA 01 len …
 *   AA 02 01 01 AE / 00 AD      power on / off      -> ACK AA 02 00 AC
 *   AA D0 04 dir bri spd act    DIY picture control (act 3 clear, 0 draw, 4 end, 1 show)
 *                               dir of "show" = movement, FAIRY_MOVE_* in config.h
 *   AA DA n  01 (idxH idxL col)*  pixels, up to 79 per packet, idx = x * 20 + y
 */
#include "fairy_ble.h"
#include "config.h"
#include "health.h"
#include "debug.h"
#include "settings.h"

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/queue.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <string>

namespace {

using FairyBle::State;

constexpr uint32_t    TASK_STACK = 8 * 1024;
constexpr UBaseType_t TASK_PRIO  = 1;
// Dual-core ESP32 / ESP32-S3: core 1 (the network task runs on core 0).
// Single-core ESP32-C3: core 0 – there is no core 1, the task would not start.
constexpr BaseType_t  TASK_CORE  = (portNUM_PROCESSORS > 1) ? 1 : 0;

constexpr uint8_t CMD_INFO   = 0x00;
constexpr uint8_t CMD_STATUS = 0x01;
constexpr uint8_t CMD_POWER  = 0x02;
constexpr uint8_t CMD_DIY    = 0xD0;
constexpr uint8_t CMD_PIXELS = 0xDA;

constexpr uint8_t DIY_SHOW  = 0x01;
constexpr uint8_t DIY_DRAW  = 0x00;
constexpr uint8_t DIY_CLEAR = 0x03;
constexpr uint8_t DIY_END   = 0x04;

constexpr uint8_t PIXELS_PER_PACKET = 79;       // official app: 4 + 1 + 79 * 3 = 242 B
constexpr uint8_t PIXEL_PACKETS     = 6;        // 5 x 79 + 5 = 400
constexpr uint8_t SEEN_MAX          = 6;

// -----------------------------------------------------------------------------
//  Shared state (main loop / web  <->  BLE task)
// -----------------------------------------------------------------------------
struct Wanted {
  Frame    frame;
  bool     haveFrame = false;
  uint32_t version   = 0;     // +1 with every changed picture
  uint8_t  bright    = 100;   // percent
  bool     power     = true;
  FairyBle::Motion motion;
};

struct Seen {
  char addr[18];
  char name[32];
  int  rssi;
};

struct Info {
  State    state = State::Idle;
  char     addr[18]   = "";
  char     name[32]   = "";
  int      rssi       = 0;
  uint16_t mtu        = 0;
  char     fw[8]      = "";
  char     model[16]  = "";
  uint16_t leds       = 0;
  uint8_t  cols = 0, rows = 0, diyType = 0;
  bool     infoOk     = false;
  bool     mismatch   = false;     // not the 400 LED / 20 x 20 / DIY 3 curtain
  int8_t   curtainOn  = -1;        // last status: 1 on, 0 off, -1 unknown
  int8_t   curtainMode = -1;       // last status mode (1 colour, 2 scene, 3 music …)
  char     error[24]  = "";        // last error code (web translates it)
  uint32_t errorAtMs  = 0;
  uint32_t connectedAtMs = 0;
  uint32_t uploads = 0, uploadFails = 0, links = 0;
  uint32_t lastUploadMs = 0, lastUploadDur = 0;
  char     lastKind[8] = "";       // full / lit / changes
  uint8_t  lastPackets = 0, lastSteps = 0, lastAcks = 0;
  Seen     seen[SEEN_MAX];
  uint8_t  seenCount = 0;
  uint32_t lastScanMs = 0;
  uint32_t shownVersion = 0;       // Wanted::version on the curtain, 0 = none
};

SemaphoreHandle_t s_mx = nullptr;
Wanted            s_want;
Info              s_info;
volatile bool     s_reconnectReq = false;
volatile bool     s_forgetReq    = false;

bool connectedState(State st) { return st == State::Ready || st == State::Sending; }

void lock()   { xSemaphoreTake(s_mx, portMAX_DELAY); }
void unlock() { xSemaphoreGive(s_mx); }

void setState(State st) {
  lock();
  const bool changed = s_info.state != st;
  s_info.state = st;
  unlock();
  if (changed) DEBUG_LOG("BLE", "State: %s", FairyBle::stateName(st));
}

void setError(const char* code) {
  lock();
  snprintf(s_info.error, sizeof(s_info.error), "%s", code);
  s_info.errorAtMs = millis();
  unlock();
}

// -----------------------------------------------------------------------------
//  BLE objects and callbacks (callbacks run in the NimBLE host task)
// -----------------------------------------------------------------------------
struct Notif {
  uint8_t len;
  uint8_t data[64];
};

QueueHandle_t                s_queue  = nullptr;
NimBLEClient*                s_client = nullptr;
NimBLERemoteCharacteristic*  s_cmd    = nullptr;
bool                         s_writeWithResponse = false;
volatile bool                s_disconnected = false;
volatile int                 s_discReason   = 0;

// The picture on the curtain in device order (index = x * 20 + y). Valid only
// while the link is up and nothing else (IR remote) changed the curtain.
uint8_t s_onCurtain[CURTAIN_PIXELS];
bool    s_onCurtainOk = false;
bool    s_diyAnswers  = true;        // does the curtain answer the short commands?
uint8_t s_traceUploads = 0;          // log the answers of the first uploads

class ClientCallbacks : public NimBLEClientCallbacks {
  void onDisconnect(NimBLEClient* client, int reason) override {
    (void)client;
    s_discReason   = reason;
    s_disconnected = true;
  }
};
ClientCallbacks s_clientCb;

void onNotify(NimBLERemoteCharacteristic* chr, uint8_t* data, size_t len, bool isNotify) {
  (void)chr; (void)isNotify;
  Notif n;
  n.len = len > sizeof(n.data) ? sizeof(n.data) : (uint8_t)len;
  memcpy(n.data, data, n.len);
  xQueueSend(s_queue, &n, 0);                   // full queue: drop, never block the host
}

// -----------------------------------------------------------------------------
//  Packets
// -----------------------------------------------------------------------------
uint8_t checksum(const uint8_t* d, size_t n) {
  uint8_t s = 0;
  for (size_t i = 0; i < n; i++) s += d[i];
  return s;
}

size_t buildPacket(uint8_t* out, uint8_t cmd, const uint8_t* payload, uint8_t n) {
  out[0] = 0xAA;
  out[1] = cmd;
  out[2] = n;
  if (n) memcpy(out + 3, payload, n);
  out[3 + n] = checksum(out, 3 + n);
  return 4 + n;
}

bool linkAlive() {
  return s_client && s_cmd && !s_disconnected && s_client->isConnected();
}

// Write one packet. Without response the stack can run out of buffers for a
// moment – a few short retries, then give up (the caller drops the link).
bool writeRaw(const uint8_t* d, size_t n) {
  for (uint8_t attempt = 0; attempt < 5; attempt++) {
    if (!linkAlive()) return false;
    if (s_cmd->writeValue(d, n, s_writeWithResponse)) return true;
    vTaskDelay(pdMS_TO_TICKS(40));
  }
  DEBUG_LOG("BLE", "Write of %u B failed", (unsigned)n);
  return false;
}

bool sendCmd(uint8_t cmd, const uint8_t* payload, uint8_t n) {
  uint8_t buf[16];
  return writeRaw(buf, buildPacket(buf, cmd, payload, n));
}

// What the curtain does with the picture (device directions)
struct Play {
  uint8_t bright = 100;
  uint8_t move   = FAIRY_MOVE_STILL;
  uint8_t speed  = 100;
  bool operator==(const Play& o) const { return bright == o.bright && move == o.move && speed == o.speed; }
};

bool sendDiy(uint8_t action, const Play& play = Play()) {
  const uint8_t p[4] = { play.move, play.bright, play.speed, action };
  return sendCmd(CMD_DIY, p, sizeof(p));
}

// -----------------------------------------------------------------------------
//  Answers
// -----------------------------------------------------------------------------
enum class Rx : uint8_t { None, Ack, Info, Status, Other };

bool framed(const Notif& n) {
  return n.len >= 4 && n.data[0] == 0xAA && n.data[2] == n.len - 4 &&
         checksum(n.data, n.len - 1) == n.data[n.len - 1];
}

// Decode one notification, update Info. *cmd = command byte of an ACK.
Rx handle(const Notif& n, uint8_t* cmd) {
  if (!framed(n)) return Rx::Other;
  *cmd = n.data[1];
  if (n.len == 4) return Rx::Ack;                // AA cmd 00 cs
  const uint8_t* p = n.data + 3;
  const uint8_t  plen = n.data[2];
  if (n.data[1] == CMD_INFO && plen >= 27) {
    lock();
    memcpy(s_info.fw, p, 5);  s_info.fw[5] = '\0';
    size_t m = 0;
    while (m < 15 && m < sizeof(s_info.model) - 1 && p[5 + m] && p[5 + m] >= 0x20 && p[5 + m] < 0x7F) {
      s_info.model[m] = (char)p[5 + m];
      m++;
    }
    s_info.model[m] = '\0';
    s_info.leds    = (uint16_t)(p[20] << 8 | p[21]);
    s_info.cols    = p[22];
    s_info.rows    = p[24];
    s_info.diyType = p[26];
    s_info.infoOk  = true;
    s_info.mismatch = !(s_info.leds == CURTAIN_PIXELS && s_info.cols == CURTAIN_W &&
                        s_info.rows == CURTAIN_H && s_info.diyType == 3);
    unlock();
    return Rx::Info;
  }
  if (n.data[1] == CMD_STATUS && plen >= 5 && p[3] <= 1) {
    lock();
    s_info.curtainOn   = p[3];
    s_info.curtainMode = (int8_t)p[4];
    unlock();
    return Rx::Status;
  }
  return Rx::Other;
}

void drain() {
  Notif n;
  uint8_t cmd;
  while (xQueueReceive(s_queue, &n, 0) == pdTRUE) handle(n, &cmd);
}

// Wait for an answer of the given kind (and command for ACKs).
// Other notifications that arrive meanwhile are processed too.
bool waitFor(Rx kind, uint8_t cmd, uint32_t timeoutMs) {
  const uint32_t start = millis();
  Notif n;
  while (millis() - start < timeoutMs) {
    if (!linkAlive()) return false;
    if (xQueueReceive(s_queue, &n, pdMS_TO_TICKS(20)) == pdTRUE) {
      uint8_t c = 0xFF;
      const Rx r = handle(n, &c);
      if (r == kind && (kind != Rx::Ack || c == cmd)) return true;
    }
  }
  return false;
}

// -----------------------------------------------------------------------------
//  Link
// -----------------------------------------------------------------------------
void closeLink() {
  if (s_client && s_client->isConnected()) {
    s_client->disconnect();
    for (int i = 0; i < 50 && s_client->isConnected(); i++) vTaskDelay(pdMS_TO_TICKS(20));
  }
  s_cmd = nullptr;
  s_disconnected = false;
  s_onCurtainOk = false;
  xQueueReset(s_queue);
}

bool startsWith(const std::string& s, const char* prefix) {
  return s.compare(0, strlen(prefix), prefix) == 0;
}

// Scan, pick the curtain, connect, check MTU, subscribe, read the info.
bool openLink(const Settings::Values& cfg) {
  // --- Scan ---
  setState(State::Scanning);
  NimBLEScan* scan = NimBLEDevice::getScan();
  scan->setActiveScan(true);                     // the name may be in the scan response
  scan->setInterval(100);
  scan->setWindow(60);                           // leave air time to WiFi
  const NimBLEScanResults res = scan->getResults(FAIRY_SCAN_MS, false);

  const NimBLEAdvertisedDevice* target = nullptr;
  Seen seen[SEEN_MAX];
  uint8_t seenCount = 0;
  for (int i = 0; i < res.getCount(); i++) {
    const NimBLEAdvertisedDevice* d = res.getDevice(i);
    if (!d) continue;
    const std::string addr = d->getAddress().toString();
    const std::string name = d->haveName() ? d->getName() : std::string();
    const bool byName = startsWith(name, FAIRY_NAME_PREFIX);
    const bool byAddr = cfg.fairyMac[0] && strcasecmp(addr.c_str(), cfg.fairyMac) == 0;
    if (!byName && !byAddr) continue;
    if (seenCount < SEEN_MAX) {
      snprintf(seen[seenCount].addr, sizeof(seen[0].addr), "%s", addr.c_str());
      snprintf(seen[seenCount].name, sizeof(seen[0].name), "%s", name.c_str());
      seen[seenCount].rssi = d->getRSSI();
      seenCount++;
    }
    if (cfg.fairyMac[0]) {
      if (byAddr) target = d;                    // the remembered one only
    } else if (!target || d->getRSSI() > target->getRSSI()) {
      target = d;                                // nothing remembered: the strongest
    }
  }
  lock();
  memcpy(s_info.seen, seen, sizeof(seen));
  s_info.seenCount  = seenCount;
  s_info.lastScanMs = millis();
  unlock();
  DEBUG_LOG("BLE", "Scan: %u curtain(s) seen", seenCount);

  if (!target) {
    DEBUG_LOG("BLE", "Curtain %s not found (switched off? phone app connected?)",
              cfg.fairyMac[0] ? cfg.fairyMac : "");
    setError("notFound");
    return false;
  }

  const std::string addr = target->getAddress().toString();
  const std::string name = target->haveName() ? target->getName() : std::string();
  const int rssi = target->getRSSI();

  // --- Connect ---
  setState(State::Connecting);
  DEBUG_LOG("BLE", "Connecting to %s \"%s\" (%d dBm)", addr.c_str(), name.c_str(), rssi);
  s_disconnected = false;
  xQueueReset(s_queue);
  if (!s_client->connect(target, true)) {
    DEBUG_LOG("BLE", "Connect failed");
    setError("connect");
    return false;
  }

  // --- MTU: a picture packet has up to 242 B ---
  uint16_t mtu = s_client->getMTU();
  if (mtu < FAIRY_MTU_MIN) {
    s_client->exchangeMTU();
    vTaskDelay(pdMS_TO_TICKS(500));
    mtu = s_client->getMTU();
  }
  DEBUG_LOG("BLE", "MTU %u", mtu);
  if (mtu < FAIRY_MTU_MIN) {
    DEBUG_LOG("BLE", "MTU %u too small for a picture (needs %u)", mtu, FAIRY_MTU_MIN);
    setError("mtu");
    return false;
  }

  // --- GATT ---
  NimBLERemoteService* svc = s_client->getService(FAIRY_SERVICE_UUID);
  NimBLERemoteCharacteristic* cmd = svc ? svc->getCharacteristic(FAIRY_CMD_UUID) : nullptr;
  NimBLERemoteCharacteristic* ntf = svc ? svc->getCharacteristic(FAIRY_NOTIFY_UUID) : nullptr;
  if (!cmd || !ntf) {
    DEBUG_LOG("BLE", "Hello Fairy service / characteristics missing");
    setError("service");
    return false;
  }
  if (!ntf->subscribe(true, onNotify)) {
    DEBUG_LOG("BLE", "Subscribe failed");
    setError("subscribe");
    return false;
  }
  s_writeWithResponse = !cmd->canWriteNoResponse();
  s_cmd = cmd;

  lock();
  snprintf(s_info.addr, sizeof(s_info.addr), "%s", addr.c_str());
  snprintf(s_info.name, sizeof(s_info.name), "%s", name.c_str());
  s_info.rssi = rssi;
  s_info.mtu  = mtu;
  s_info.infoOk = false;
  s_info.mismatch = false;
  s_info.connectedAtMs = millis();
  s_info.links++;
  unlock();

  // --- Device info: is this the 20 x 20 curtain? ---
  static const uint8_t INFO_REQ[] = { 0xAA, 0x00, 0x00, 0xAA };
  if (writeRaw(INFO_REQ, sizeof(INFO_REQ)) && waitFor(Rx::Info, 0, FAIRY_ACK_TIMEOUT_MS)) {
    lock();
    const Info i = s_info;
    unlock();
    DEBUG_LOG("BLE", "Curtain fw %s, model %s, %u LED, %ux%u, DIY type %u%s",
              i.fw, i.model, i.leds, i.cols, i.rows, i.diyType,
              i.mismatch ? "  <-- NOT the 20x20 curtain, pictures may look wrong" : "");
  } else {
    if (!linkAlive()) { setError("disconnected"); return false; }
    DEBUG_LOG("BLE", "No device info answer (continuing)");
  }

  // Remember this curtain, so a neighbour's one is never taken later.
  if (!cfg.fairyMac[0]) {
    Settings::Values v = Settings::get();
    snprintf(v.fairyMac, sizeof(v.fairyMac), "%s", addr.c_str());
    Settings::set(v);
    DEBUG_LOG("BLE", "Curtain %s remembered", addr.c_str());
  }
  return true;
}

// -----------------------------------------------------------------------------
//  Commands
// -----------------------------------------------------------------------------
bool requestStatus() {
  static const uint8_t REQ[] = { 0xAA, 0x01, 0x00, 0xAB };
  drain();
  if (!writeRaw(REQ, sizeof(REQ))) return false;
  return waitFor(Rx::Status, 0, FAIRY_ACK_TIMEOUT_MS);
}

bool sendPower(bool on) {
  const uint8_t p = on ? 1 : 0;
  xQueueReset(s_queue);
  if (!sendCmd(CMD_POWER, &p, 1)) return false;
  if (!waitFor(Rx::Ack, CMD_POWER, FAIRY_ACK_TIMEOUT_MS)) {
    // No ACK – ask for the status instead: some firmwares may only answer that.
    bool confirmed = false;
    if (requestStatus()) {
      lock();
      confirmed = s_info.curtainOn == (on ? 1 : 0);
      unlock();
    }
    if (!confirmed) {
      DEBUG_LOG("BLE", "Power %s not confirmed", on ? "on" : "off");
      setError("noAck");
      return false;
    }
  }
  DEBUG_LOG("BLE", "Curtain %s", on ? "ON" : "OFF");
  return true;
}

// Interruptible pause: returns false as soon as the link is gone.
bool pause(uint32_t ms) {
  const uint32_t start = millis();
  while (millis() - start < ms) {
    if (!linkAlive()) return false;
    vTaskDelay(pdMS_TO_TICKS(ms - (millis() - start) > 20 ? 20 : 1));
  }
  return linkAlive();
}

// --- Picture upload ----------------------------------------------------------
struct Steps { uint8_t sent = 0, acked = 0; };

// Wait until the curtain answers command cmd, at most timeoutMs. The answer is
// any valid packet with the same command byte (AA cmd 00 cs, or an echo).
// Returns false only when the link is gone; no answer is not an error.
bool settle(uint8_t cmd, uint32_t timeoutMs, Steps& st) {
  const uint32_t start = millis();
  st.sent++;
  Notif n;
  for (;;) {
    if (!linkAlive()) return false;
    const uint32_t gone = millis() - start;
    if (gone >= timeoutMs) return true;
    const uint32_t left = timeoutMs - gone;
    if (xQueueReceive(s_queue, &n, pdMS_TO_TICKS(left < 20 ? left : 20) + 1) != pdTRUE) continue;
    uint8_t c = 0xFF;
    handle(n, &c);
    const bool match = n.len >= 4 && n.data[0] == 0xAA && n.data[1] == cmd;
    if (s_traceUploads) {
      DEBUG_LOG("BLE", "  answer to %02X after %lu ms: %02X %02X %02X %02X (%u B)%s", cmd,
                (unsigned long)(millis() - start), n.data[0], n.data[1], n.data[2], n.data[3],
                n.len, match ? "" : "  - something else");
    }
    if (match) { st.acked++; return pause(FAIRY_ACK_GAP_MS); }
  }
}

// One step of the upload. Safe: the full pause. Fast: until the answer, the
// pause is only the time-out – never slower than the safe upload.
bool step(bool fast, uint8_t cmd, uint32_t waitMs, Steps& st) {
  return fast ? settle(cmd, waitMs, st) : pause(waitMs);
}

// Picture in the curtain's own order, mounting corrections applied.
void toDevice(const Frame& view, const Settings::Values& cfg, uint8_t* out) {
  Frame f;
  Draw::transform(view, f, cfg.fairyRotation, cfg.fairyFlipH, cfg.fairyFlipV);
  for (uint16_t i = 0; i < CURTAIN_PIXELS; i++) {
    const uint8_t c = f.get(i / CURTAIN_H, i % CURTAIN_H);
    out[i] = Draw::validColor(c) ? c : PX_OFF;
  }
}

// Brightness and movement for the curtain, mounting corrections applied to
// the direction the same way Draw::transform() applies them to the picture.
Play toPlay(uint8_t bright, const FairyBle::Motion& m, const Settings::Values& cfg) {
  Play p;
  p.bright = bright;
  if (!m.dx && !m.dy && !m.blink) return p;
  p.speed = m.speed;
  if (m.blink) { p.move = FAIRY_MOVE_BLINK; return p; }
  int8_t x = m.dx, y = m.dy;
  for (uint8_t t = 0; t < (cfg.fairyRotation / 90) % 4; t++) { const int8_t nx = -y; y = x; x = nx; }
  if (cfg.fairyFlipH) x = -x;
  if (cfg.fairyFlipV) y = -y;
  p.move = x < 0 ? FAIRY_MOVE_LEFT : x > 0 ? FAIRY_MOVE_RIGHT : y < 0 ? FAIRY_MOVE_UP : FAIRY_MOVE_DOWN;
  return p;
}

// Send a picture. FAIRY_SPEED_SAFE copies the official app: clear, all 400
// points, fixed pauses. FAST sends only the lit points after the clear, each
// packet as soon as the previous one is answered. DELTA sends
// only the points that differ and does not clear – unless full is set.
// quiet: a step of an effect, logged only now and then.
bool upload(const Frame& view, const Play& play, const Settings::Values& cfg, bool full, bool quiet) {
  static uint8_t want[CURTAIN_PIXELS];             // BLE task only, off the stack
  static uint8_t pkt[4 + 1 + PIXELS_PER_PACKET * 3];
  static uint8_t payload[1 + PIXELS_PER_PACKET * 3];
  toDevice(view, cfg, want);

  const bool    fast = cfg.fairySpeed != FAIRY_SPEED_SAFE;
  const uint8_t per  = PIXELS_PER_PACKET;
  uint16_t lit = 0, changed = 0;
  for (uint16_t i = 0; i < CURTAIN_PIXELS; i++) {
    if (want[i] != PX_OFF)          lit++;
    if (want[i] != s_onCurtain[i])  changed++;
  }
  // Changes only: when the curtain's picture is known and it is not more work
  // A step of an effect never clears – the curtain would flash
  const bool delta = cfg.fairySpeed == FAIRY_SPEED_DELTA && s_onCurtainOk && !full &&
                     (quiet || (changed + per - 1) / per <= (lit + per - 1) / per);
  const char* kind = !fast ? "full" : delta ? "changes" : "lit";

  const uint32_t t0 = millis();
  Steps    st;
  uint8_t  packets = 0;
  bool     ok = true;
  s_onCurtainOk = false;                           // unknown until all is sent
  xQueueReset(s_queue);

  // A short command and its answer. The answer needs a moment on the air, so
  // it may take longer than the app's pause – unless this curtain never answers.
  uint8_t diyAnswers = 0;
  auto diy = [&](uint8_t action, uint32_t waitMs) {
    xQueueReset(s_queue);                          // a late answer is not this one's
    if (!sendDiy(action)) return false;
    if (fast && s_diyAnswers && waitMs < FAIRY_ACK_WAIT_MS) waitMs = FAIRY_ACK_WAIT_MS;
    const uint8_t before = st.acked;
    const bool alive = step(fast, CMD_DIY, waitMs, st);
    diyAnswers += st.acked - before;
    return alive;
  };
  uint8_t n = 1;
  payload[0] = 0x01;                               // DIY canvas slot
  auto flush = [&](uint32_t waitMs) {
    const size_t len = buildPacket(pkt, CMD_PIXELS, payload, n);
    n = 1;
    packets++;
    xQueueReset(s_queue);
    return writeRaw(pkt, len) && step(fast, CMD_PIXELS, waitMs, st);
  };

  if (!delta) ok = diy(DIY_CLEAR, FAIRY_CMD_GAP_MS);
  ok = ok && diy(DIY_DRAW, FAIRY_DRAW_SETTLE_MS);
  for (uint16_t i = 0; ok && i < CURTAIN_PIXELS; i++) {
    if (!(delta ? want[i] != s_onCurtain[i] : (!fast || want[i] != PX_OFF))) continue;
    if (n == 1 + per * 3) ok = flush(FAIRY_PIXEL_GAP_MS);
    payload[n++] = i >> 8;
    payload[n++] = i & 0xFF;
    payload[n++] = want[i];
  }
  // The last packet: a whole picture gets the long pause of the app
  if (ok && n > 1) ok = flush(delta ? FAIRY_PIXEL_GAP_MS : FAIRY_PROCESS_MS);
  ok = ok && diy(DIY_END, FAIRY_CMD_GAP_MS) && sendDiy(DIY_SHOW, play) &&
       (fast || pause(FAIRY_SHOW_MS));
  if (ok && fast) s_diyAnswers = diyAnswers > 0;

  const uint32_t dur = millis() - t0;
  lock();
  if (ok) {
    s_info.uploads++;
    s_info.lastUploadMs  = millis();
    s_info.lastUploadDur = dur;
    snprintf(s_info.lastKind, sizeof(s_info.lastKind), "%s", kind);
    s_info.lastPackets = packets;
    s_info.lastSteps   = st.sent;
    s_info.lastAcks    = st.acked;
  } else {
    s_info.uploadFails++;
  }
  unlock();
  if (ok) {
    memcpy(s_onCurtain, want, sizeof(want));
    s_onCurtainOk = true;
    if (s_traceUploads) s_traceUploads--;
    static uint32_t s_quietLogMs = 0;
    if (!quiet || millis() - s_quietLogMs >= FAIRY_ANIM_LOG_MS) {
      if (quiet) s_quietLogMs = millis();
      DEBUG_LOG("BLE", "%s sent in %lu ms (%s, %u packets, %u points, answers %u/%u, brightness %u %%, movement %u)",
                quiet ? "Effect step" : "Picture", (unsigned long)dur, kind, packets,
                !fast ? CURTAIN_PIXELS : delta ? changed : lit, st.acked, st.sent, play.bright, play.move);
    }
  } else {
    DEBUG_LOG("BLE", "Picture upload aborted – will be sent again");
    setError("write");
  }
  return ok;
}

// -----------------------------------------------------------------------------
//  Task
// -----------------------------------------------------------------------------
void task(void*) {
  bool     linkUp = false;
  uint32_t backoff = 0, nextTryMs = 0;
  uint32_t lastPing = 0, lastUpload = 0;
  uint8_t  pingFails = 0;
  // What the curtain shows now (valid only while the link is up)
  bool     shown = false;
  uint32_t shownVersion = 0;
  Play     shownPlay;                     // brightness and movement
  uint32_t shownMount = 0;                // rotation / flips used for that picture
  int8_t   shownPower = -1;               // -1 unknown
  int8_t   shownMode  = -1;               // work mode the curtain reported after our picture
  uint8_t  shownSpeed = 0xFF;             // fairySpeed used for it
  bool     forceSafe  = false;            // fast upload broke the link
  uint8_t  userSpeed  = 0xFF;             // fairySpeed in the settings

  auto dropLink = [&](const char* why) {
    DEBUG_LOG("BLE", "Link closed: %s (reason %d)", why, (int)s_discReason);
    if (linkUp && !forceSafe && lastUpload && shownSpeed != FAIRY_SPEED_SAFE &&
        millis() - lastUpload < FAIRY_FAST_FAIL_MS) {
      forceSafe = true;
      DEBUG_LOG("BLE", "Link lost right after a fast upload - using the slow one from now on");
    }
    closeLink();
    linkUp = false;
    shown = false;
    shownPower = -1;
    backoff = backoff ? (backoff * 2 > FAIRY_BACKOFF_MAX_MS ? FAIRY_BACKOFF_MAX_MS : backoff * 2) : 2000;
    nextTryMs = millis() + backoff;
    DEBUG_LOG("BLE", "Next attempt in %lu s", (unsigned long)(backoff / 1000));
  };

  Health::watchThisTask();
  for (;;) {
    Health::feed();
    Settings::Values cfg = Settings::get();
    if (cfg.fairySpeed != userSpeed) { userSpeed = cfg.fairySpeed; forceSafe = false; }

    if (s_forgetReq) {
      s_forgetReq = false;
      Settings::Values v = cfg;
      v.fairyMac[0] = '\0';
      Settings::set(v);
      s_reconnectReq = true;
      DEBUG_LOG("BLE", "Curtain address forgotten");
      continue;                              // re-read the settings
    }
    if (forceSafe) cfg.fairySpeed = FAIRY_SPEED_SAFE;   // this copy only, never saved
    if (s_reconnectReq) {
      s_reconnectReq = false;
      if (linkUp) { closeLink(); linkUp = false; shown = false; shownPower = -1; }
      backoff = 0;
      nextTryMs = millis();
    }

    if (!cfg.fairyEnabled) {
      if (linkUp) { closeLink(); linkUp = false; shown = false; shownPower = -1; DEBUG_LOG("BLE", "Disabled – link closed"); }
      setState(State::Disabled);
      vTaskDelay(pdMS_TO_TICKS(300));
      continue;
    }

    lock();
    const Wanted w = s_want;
    unlock();
    if (!w.haveFrame) { setState(State::Idle); vTaskDelay(pdMS_TO_TICKS(200)); continue; }

    // --- (Re)connect ---
    if (!linkUp) {
      if ((int32_t)(millis() - nextTryMs) < 0) { setState(State::Backoff); vTaskDelay(pdMS_TO_TICKS(200)); continue; }
      if (openLink(cfg)) {
        linkUp = true;
        s_traceUploads = 3;
        s_diyAnswers = true;
        backoff = 0;
        pingFails = 0;
        lastPing = millis();
        setState(State::Ready);
      } else {
        dropLink("open failed");
        continue;
      }
    }

    // --- Connected ---
    drain();
    if (s_disconnected || !s_client->isConnected()) { setError("disconnected"); dropLink("disconnected"); continue; }

    bool ok = true;
    if (shownPower != (w.power ? 1 : 0)) {
      ok = sendPower(w.power);
      if (ok) {
        shownPower = w.power ? 1 : 0;
        if (w.power) shown = false;          // after power on: send the whole picture again
      }
    }
    if (ok && w.power) {
      const bool refreshDue = cfg.fairyRefreshMin &&
                              millis() - lastUpload >= cfg.fairyRefreshMin * 60000UL;
      const uint32_t mount  = cfg.fairyRotation | (cfg.fairyFlipH ? 0x10000u : 0) | (cfg.fairyFlipV ? 0x20000u : 0);
      const Play play       = toPlay(w.bright, w.motion, cfg);
      // A picture the curtain has been moving is always replaced as a whole
      const bool wasMoving  = shown && shownPlay.move != FAIRY_MOVE_STILL;
      const bool newFrame   = !shown || w.version != shownVersion || mount != shownMount || refreshDue ||
                              (wasMoving && play.move == FAIRY_MOVE_STILL);
      const uint32_t gap    = w.motion.animated ? FAIRY_ANIM_GAP_MS : FAIRY_MIN_FRAME_GAP_MS;
      if (newFrame && (!shown || millis() - lastUpload >= gap)) {
        if (!w.motion.animated) setState(State::Sending);
        // Changes only when our picture is surely still there; the regular
        // refresh repairs anything that got lost
        const bool full = !shown || refreshDue || wasMoving || cfg.fairySpeed != shownSpeed;
        ok = upload(w.frame, play, cfg, full, w.motion.animated);
        shownSpeed = cfg.fairySpeed;
        lastUpload = millis();
        shownMode  = -1;
        if (ok) { shown = true; shownVersion = w.version; shownPlay = play; shownMount = mount; }
        else    { shown = false; }
      } else if (shown && !newFrame && !(play == shownPlay)) {
        ok = sendDiy(DIY_SHOW, play);        // brightness / movement alone: no new upload
        shownMode = -1;
        if (ok) {
          shownPlay = play;
          DEBUG_LOG("BLE", "Brightness %u %%, movement %u, speed %u", play.bright, play.move, play.speed);
        }
      }
    }

    lock();
    s_info.shownVersion = ok && shown ? shownVersion : 0;
    unlock();

    // --- Keep-alive ---
    if (ok && millis() - lastPing >= FAIRY_PING_MS) {
      lastPing = millis();
      if (requestStatus()) {
        pingFails = 0;
        // Another mode than after our picture = switched with the IR remote:
        // the next picture has to be sent whole
        lock();
        const int8_t mode = s_info.curtainMode;
        unlock();
        if (shownMode < 0) shownMode = mode;
        else if (mode != shownMode) { s_onCurtainOk = false; shownMode = mode; }
      } else if (++pingFails >= FAIRY_PING_FAILS_MAX) {
        setError("ping");
        ok = false;
      } else {
        DEBUG_LOG("BLE", "No status answer (%u/%u)", pingFails, FAIRY_PING_FAILS_MAX);
      }
    }

    if (!ok) { dropLink("error"); continue; }
    setState(State::Ready);
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

}  // namespace

namespace FairyBle {

void begin() {
  s_mx    = xSemaphoreCreateMutex();
  s_queue = xQueueCreate(16, sizeof(Notif));
  NimBLEDevice::init("");
  NimBLEDevice::setMTU(FAIRY_MTU_WANTED);
  s_client = NimBLEDevice::createClient();
  s_client->setClientCallbacks(&s_clientCb, false);
  s_client->setConnectTimeout(FAIRY_CONNECT_TIMEOUT_MS);   // NimBLE-Arduino 2.x: milliseconds
  xTaskCreatePinnedToCore(task, "fairy", TASK_STACK, nullptr, TASK_PRIO, nullptr, TASK_CORE);
  DEBUG_LOG("BLE", "Bluetooth started");
}

void show(const Frame& f, uint8_t brightPercent, const Motion& motion) {
  if (brightPercent < 1)   brightPercent = 1;
  if (brightPercent > 100) brightPercent = 100;
  lock();
  if (!s_want.haveFrame || s_want.frame != f) {
    s_want.frame = f;
    s_want.haveFrame = true;
    s_want.version++;
  }
  s_want.bright = brightPercent;
  s_want.motion = motion;
  unlock();
}

bool delivered() {
  lock();
  const bool ok = s_want.haveFrame && s_info.shownVersion == s_want.version && connectedState(s_info.state);
  unlock();
  return ok;
}

void power(bool on) {
  lock();
  s_want.power = on;
  unlock();
}

void reconnect() { s_reconnectReq = true; }
void forget()    { s_forgetReq = true; }

State state() {
  lock();
  const State st = s_info.state;
  unlock();
  return st;
}

bool connected() { return connectedState(state()); }

const char* stateName(State s) {
  switch (s) {
    case State::Disabled:   return "disabled";
    case State::Idle:       return "idle";
    case State::Scanning:   return "scanning";
    case State::Connecting: return "connecting";
    case State::Ready:      return "ready";
    case State::Sending:    return "sending";
    case State::Backoff:    return "backoff";
  }
  return "?";
}

void statusJson(JsonObject o) {
  // Text fields are passed as (const char*): ArduinoJson may keep a char
  // ARRAY only as a pointer (like a string literal) – and `i` is a local copy
  // that is gone before the JSON is sent (garbage in the web page).
  lock();
  const Info i = s_info;
  const bool power = s_want.power;
  const uint8_t bright = s_want.bright;
  unlock();
  const uint32_t now = millis();
  o["state"]   = stateName(i.state);
  o["addr"]    = (const char*)i.addr;
  o["name"]    = (const char*)i.name;
  o["rssi"]    = i.rssi;
  o["mtu"]     = i.mtu;
  o["power"]   = power;
  o["bright"]  = bright;
  if (i.infoOk) {
    o["fw"]       = (const char*)i.fw;
    o["model"]    = (const char*)i.model;
    o["leds"]     = i.leds;
    o["cols"]     = i.cols;
    o["rows"]     = i.rows;
    o["diyType"]  = i.diyType;
    o["mismatch"] = i.mismatch;
  }
  if (i.curtainOn >= 0) o["curtainOn"] = i.curtainOn == 1;
  if (i.curtainMode >= 0) o["curtainMode"] = i.curtainMode;
  if (i.error[0]) {
    o["error"]    = (const char*)i.error;
    o["errorAgo"] = (now - i.errorAtMs) / 1000;
  }
  if (i.connectedAtMs && (i.state == State::Ready || i.state == State::Sending))
    o["connectedS"] = (now - i.connectedAtMs) / 1000;
  o["uploads"]     = i.uploads;
  o["uploadFails"] = i.uploadFails;
  o["links"]       = i.links;
  if (i.lastUploadMs) {
    o["lastUploadAgo"] = (now - i.lastUploadMs) / 1000;
    o["lastUploadMs"]  = i.lastUploadDur;
    o["lastKind"]      = (const char*)i.lastKind;
    o["lastPackets"]   = i.lastPackets;
    o["lastSteps"]     = i.lastSteps;
    o["lastAcks"]      = i.lastAcks;
  }
  JsonArray seen = o["seen"].to<JsonArray>();
  for (uint8_t k = 0; k < i.seenCount; k++) {
    JsonObject d = seen.add<JsonObject>();
    d["addr"] = (const char*)i.seen[k].addr;
    d["name"] = (const char*)i.seen[k].name;
    d["rssi"] = i.seen[k].rssi;
  }
}

void printInfo() {
  lock();
  const Info i = s_info;
  unlock();
  DEBUG_LOG("INFO", "Curtain: %s, %s \"%s\" %d dBm, MTU %u, fw %s, %u LED %ux%u",
            stateName(i.state), i.addr[0] ? i.addr : "-", i.name, i.rssi, i.mtu,
            i.infoOk ? i.fw : "?", i.leds, i.cols, i.rows);
  DEBUG_LOG("INFO", "Curtain: %lu pictures, %lu failed, %lu links, last error \"%s\"",
            (unsigned long)i.uploads, (unsigned long)i.uploadFails, (unsigned long)i.links, i.error);
}

}  // namespace FairyBle
