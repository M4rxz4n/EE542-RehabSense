// ble_link.h - the NimBLE side of the Bluetooth link: GATT table, advertising,
// callbacks, transmit power and the outgoing queues. Internal to src/link:
// the rest of the firmware uses ble.h, which decides what the bytes mean.
//
// Split out of v8's ble.cpp in v9. Behaviour is unchanged: callbacks run on the
// Bluetooth task and only queue; everything else runs on the main loop.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace blelink {

// Characteristics, A5B1000N-... (see ble.h for what each carries)
enum Chr : uint8_t { CTRL, RAW, EVENTS, STATUS, BACKFILL, CALIB, CONFIG, XFER, TEXT, N_CHR };

// One write from the app. Writes to 0007 (calibration) arrive with the
// internal opcode wire::C_INTERNAL_CALIB_WRITE in front.
struct Cmd { uint8_t len; uint8_t d[127]; };

void begin(int txDbm);                 // GATT table and transmit power
void startAdvertising();               // after the first status / config / calib values are set
bool started();                        // begin() has run
bool connected();
bool subscribed(Chr c);                // RAW, EVENTS or TEXT notifications on

// Commands from the app, in order. peek leaves it queued.
bool peekCommand(Cmd &c);
bool popCommand(Cmd &c);

// Characteristic values
void setValue(Chr c, const uint8_t *b, size_t n);
void notifyIfConnected(Chr c, const uint8_t *b, size_t n);   // custom value, to the client
void notifyValue(Chr c);                                     // the stored value, if connected

// Outgoing queues, drained a little every tick; an item leaves its queue only
// once NimBLE has accepted it.
void queueEvent(const uint8_t *frame, uint8_t n);   // drops the oldest when full
void queueText(const char *s, size_t n);            // drops the line when full
void drainEvents();                                 // up to 4 per call
void drainText();                                   // up to 2 notifications per call
void clearQueues();

// Transmit power, dBm (-24..20, chip steps of 3)
bool setTxDbm(int dbm);
int  txDbm();

}  // namespace blelink
