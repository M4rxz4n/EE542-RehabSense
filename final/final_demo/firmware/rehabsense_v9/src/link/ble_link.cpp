// ble_link.cpp - NimBLE GATT server, callbacks, transmit power, outgoing queues.
// Code moved from v8's ble.cpp; see ble_link.h.
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <esp_bt.h>
#include <string.h>
#include "ble_link.h"
#include "ble.h"
#include "rs_proto.h"

#define TEAM_UUID(n) "a5b1" n "-7c4e-4d9a-9e3f-1d2c3b4a5968"

namespace blelink {
namespace {

QueueHandle_t cmdQ = nullptr;
NimBLECharacteristic *ch[N_CHR] = {};
volatile bool isConnected = false;
volatile bool sub[N_CHR] = {};          // RAW, EVENTS, TEXT: what the client turned notifications on for
int  powerDbm = 0;                      // transmit power, dBm (see setTxDbm)
int  connHandle = -1;                   // live connection, -1 = none

struct EvOut { uint8_t n; uint8_t b[wire::HEADER_BYTES + 2 + 16]; };
EvOut    evQ[24];
uint8_t  evHead = 0, evTail = 0;
char     txQ[3072];                     // printed lines for 000A
uint16_t txHead = 0, txTail = 0;
constexpr uint8_t EVQ_N = sizeof(evQ) / sizeof(evQ[0]);

// ---- transmit power ----
//
// On the ESP32-S3, power is kept per state and per connection handle, so it is
// set with the "enhanced" API for advertising, scanning, initiating, the
// default, and every live connection (also re-applied in onConnect). The plain
// NimBLEDevice::setPower() did not reach an existing connection and read back 0.

esp_power_level_t txLevel(int dbm) {
  if (dbm >= 20) return ESP_PWR_LVL_P20;
  int step = (dbm >= 0) ? dbm / 3 : -((-dbm + 2) / 3);       // round toward the lower step
  int lvl = (int)ESP_PWR_LVL_N0 + step;
  if (lvl < (int)ESP_PWR_LVL_N24) lvl = ESP_PWR_LVL_N24;
  if (lvl > (int)ESP_PWR_LVL_P18) lvl = ESP_PWR_LVL_P18;
  return (esp_power_level_t)lvl;
}

int levelDbm(esp_power_level_t l) {
  if (l == ESP_PWR_LVL_P20) return 20;
  return ((int)l - (int)ESP_PWR_LVL_N0) * 3;
}

void applyConnPower(uint16_t h) {
  esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_CONN, h, txLevel(powerDbm));
}

// ---- callbacks: run on the Bluetooth task, so they only queue ----

void enqueue(uint8_t prefix, const uint8_t *data, size_t n) {
  if (!cmdQ) return;
  Cmd c;
  size_t k = 0;
  if (prefix) c.d[k++] = prefix;
  if (n > sizeof(c.d) - k) n = sizeof(c.d) - k;
  memcpy(c.d + k, data, n);
  c.len = (uint8_t)(k + n);
  if (c.len) xQueueSend(cmdQ, &c, 0);
}

class ServerCB : public NimBLEServerCallbacks {
 public:
  void onConnect(NimBLEServer *s, NimBLEConnInfo &info) override {
    isConnected = true;
    connHandle = info.getConnHandle();
    applyConnPower(info.getConnHandle());    // power for this connection (S3: set per handle)
    Serial.printf("# BLE: connected %s, MTU %u\n",
                  info.getAddress().toString().c_str(), (unsigned)info.getMTU());
    // 15-30 ms interval; 6 s supervision timeout (v8) so a short radio fade
    // while the arm moves doesn't end the link (no antenna on the U.FL). 6 s is the
    // longest Apple centrals accept (Accessory Design Guidelines); 10 s dropped a Mac.
    s->updateConnParams(info.getConnHandle(), 12, 24, 0, 600);
  }
  void onDisconnect(NimBLEServer *s, NimBLEConnInfo &info, int reason) override {
    isConnected = false;                     // counting and haptics carry on
    connHandle = -1;
    Serial.printf("# BLE: disconnected, reason 0x%02X\n", reason);
    sub[RAW] = false;
    sub[EVENTS] = false;
    sub[TEXT] = false;
    NimBLEDevice::startAdvertising();        // so the app or viewer can reconnect
  }
};

class ControlCB : public NimBLECharacteristicCallbacks {
 public:
  void onWrite(NimBLECharacteristic *c, NimBLEConnInfo &info) override {
    NimBLEAttValue v = c->getValue();
    if (v.length() && v.data()[0] == wire::C_ABORT_CALIBRATION) calibAbort = true;   // calibration blocks the loop
    enqueue(0, v.data(), v.length());
  }
};

class CalibWriteCB : public NimBLECharacteristicCallbacks {
 public:
  void onWrite(NimBLECharacteristic *c, NimBLEConnInfo &info) override {
    NimBLEAttValue v = c->getValue();
    enqueue(wire::C_INTERNAL_CALIB_WRITE, v.data(), v.length());
  }
};

// Notifications with a custom value go to every connected client whether it
// subscribed or not, and NimBLE has only about 12 buffers for them. So: send only
// what the client asked for (onSubscribe), and queue events and printed lines
// instead of sending a burst at once (bursts used to drop most of the lines).
class SubscribeCB : public NimBLECharacteristicCallbacks {
 public:
  void onSubscribe(NimBLECharacteristic *c, NimBLEConnInfo &info, uint16_t subValue) override {
    bool on = subValue != 0;
    for (Chr k : {RAW, EVENTS, TEXT})
      if (c == ch[k]) sub[k] = on;
    // Serial only (not Log): this runs on the Bluetooth task, and Log also
    // feeds the 000A queue the main loop drains. If an app reports a
    // subscribe timeout and this line never appears, the request never
    // reached the sleeve.
    Serial.printf("# BLE: client %s %s\n", on ? "subscribed to" : "unsubscribed from",
                  c->getUUID().toString().c_str());
  }
};

ServerCB     serverCB;
SubscribeCB  subscribeCB;
ControlCB    controlCB;
CalibWriteCB calibCB;

}  // namespace

// ---- setup ----

void begin(int dbm) {
  cmdQ = xQueueCreate(8, sizeof(Cmd));
  NimBLEDevice::init("RehabSense");
  NimBLEDevice::setMTU(247);
  setTxDbm(dbm);
  NimBLEServer *srv = NimBLEDevice::createServer();
  srv->setCallbacks(&serverCB, false);
  NimBLEService *svc = srv->createService(TEAM_UUID("0001"));
  ch[CTRL]     = svc->createCharacteristic(TEAM_UUID("0002"), NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  ch[RAW]      = svc->createCharacteristic(TEAM_UUID("0003"), NIMBLE_PROPERTY::NOTIFY);
  ch[EVENTS]   = svc->createCharacteristic(TEAM_UUID("0004"), NIMBLE_PROPERTY::NOTIFY);
  ch[STATUS]   = svc->createCharacteristic(TEAM_UUID("0005"), NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
  ch[BACKFILL] = svc->createCharacteristic(TEAM_UUID("0006"), NIMBLE_PROPERTY::NOTIFY);
  ch[CALIB]    = svc->createCharacteristic(TEAM_UUID("0007"), NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE, 128);
  ch[CONFIG]   = svc->createCharacteristic(TEAM_UUID("0008"), NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY, 128);
  ch[XFER]     = svc->createCharacteristic(TEAM_UUID("0009"), NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY, 64);
  ch[TEXT]     = svc->createCharacteristic(TEAM_UUID("000a"), NIMBLE_PROPERTY::NOTIFY);
  ch[CTRL]->setCallbacks(&controlCB);
  ch[CALIB]->setCallbacks(&calibCB);
  ch[RAW]->setCallbacks(&subscribeCB);
  ch[EVENTS]->setCallbacks(&subscribeCB);
  ch[TEXT]->setCallbacks(&subscribeCB);
  uint8_t xfer[63] = {0};
  ch[XFER]->setValue(xfer, sizeof(xfer));
  // A service that isn't started is left out of the GATT table on older NimBLE;
  // 2.5 starts services with the server and marks this call deprecated (a no-op).
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
  svc->start();
#pragma GCC diagnostic pop
}

// Called by ble.cpp once the first status/config/calib values are set.
// The team client finds the sleeve by name, so the name goes in the advertising
// packet; the 128-bit service UUID goes in the scan response.
void startAdvertising() {
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  NimBLEAdvertisementData ad, sr;
  ad.setFlags(0x06);
  ad.setName("RehabSense");
  sr.addServiceUUID(TEAM_UUID("0001"));
  adv->setAdvertisementData(ad);
  adv->setScanResponseData(sr);
  adv->enableScanResponse(true);
  adv->start();
}

bool started()        { return ch[EVENTS] != nullptr; }
bool connected()      { return isConnected; }
bool subscribed(Chr c) { return sub[c]; }

bool peekCommand(Cmd &c) { return cmdQ && xQueuePeek(cmdQ, &c, 0) == pdTRUE; }
bool popCommand(Cmd &c)  { return cmdQ && xQueueReceive(cmdQ, &c, 0) == pdTRUE; }

void setValue(Chr c, const uint8_t *b, size_t n) { if (ch[c]) ch[c]->setValue(b, n); }
void notifyIfConnected(Chr c, const uint8_t *b, size_t n) { if (isConnected && ch[c]) ch[c]->notify(b, n); }
void notifyValue(Chr c) { if (isConnected && ch[c]) ch[c]->notify(); }

// ---- queues ----

void queueEvent(const uint8_t *frame, uint8_t n) {
  uint8_t nx = (evHead + 1) % EVQ_N;
  if (nx == evTail) evTail = (evTail + 1) % EVQ_N;   // full: drop the oldest
  memcpy(evQ[evHead].b, frame, n);
  evQ[evHead].n = n;
  evHead = nx;
}

void drainEvents() {
  for (int k = 0; k < 4 && evTail != evHead; k++) {
    if (!ch[EVENTS]->notify(evQ[evTail].b, evQ[evTail].n)) return;   // no buffer free: try next tick
    evTail = (evTail + 1) % EVQ_N;
  }
}

void queueText(const char *s, size_t n) {
  const uint16_t N = sizeof(txQ);
  uint16_t used = (txHead + N - txTail) % N;
  if (n > (size_t)(N - 1 - used)) return;  // queue full: drop this line rather than half of it
  for (size_t i = 0; i < n; i++) { txQ[txHead] = s[i]; txHead = (txHead + 1) % N; }
}

void drainText() {
  const uint16_t N = sizeof(txQ);
  for (int k = 0; k < 2 && txTail != txHead; k++) {
    uint8_t chunk[wire::FRAME_MAX];
    uint16_t n = 0, lastNl = 0, i = txTail;
    while (i != txHead && n < sizeof(chunk)) {
      chunk[n++] = (uint8_t)txQ[i];
      if (txQ[i] == '\n') lastNl = n;
      i = (i + 1) % N;
    }
    if (n == sizeof(chunk) && lastNl) n = lastNl;     // whole lines per notification when they fit
    if (!ch[TEXT]->notify(chunk, n)) return;
    txTail = (txTail + n) % N;
  }
}

void clearQueues() { evHead = evTail = 0; txHead = txTail = 0; }

// ---- power ----

bool setTxDbm(int dbm) {
  if (dbm < -24 || dbm > 20) return false;
  powerDbm = levelDbm(txLevel(dbm));
  esp_power_level_t l = txLevel(dbm);
  bool ok = esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_DEFAULT, 0, l) == ESP_OK;
  esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_ADV, 0, l);
  esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_SCAN, 0, l);
  esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_INIT, 0, l);
  if (connHandle >= 0) applyConnPower((uint16_t)connHandle);
  return ok;
}

int txDbm() {                              // read back what the controller uses for advertising
  esp_power_level_t l = esp_ble_tx_power_get_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_ADV, 0);
  if ((int)l < 0 || (int)l > (int)ESP_PWR_LVL_P20) return powerDbm;
  return levelDbm(l);
}

}  // namespace blelink
