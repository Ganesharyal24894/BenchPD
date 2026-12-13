// Key events from the two buttons: debounce, short press, long press,
// repeat while held, and both keys together (control panel D1, D17).
//
// The main loop gives the raw key bits and the time. No hardware access.
// Main loop context only.

#ifndef KEYS_H
#define KEYS_H

#include <stdbool.h>
#include <stdint.h>

// Raw key bits, the same as BTN_FWD and BTN_BACK of the button driver.
#define KEYS_RAW_FWD  0x01u // fwd/top
#define KEYS_RAW_BACK 0x02u // back/down

// Times in ms (D17, starting values; tune on the bench).
#define KEYS_SAMPLE_MS       5u    // raw keys read at most this often
#define KEYS_DEBOUNCE_MS     20u   // a level must stay this long
#define KEYS_LONG_MS         700u  // KEV_LONG of one key
#define KEYS_REPEAT_START_MS 500u  // first KEV_REPEAT after the press
#define KEYS_REPEAT_MS       150u  // time between repeat ticks
#define KEYS_REPEAT_FAST_MS  50u   // time between ticks after ...
#define KEYS_REPEAT_FAST_AFTER_MS 2000u // ... this much repeat
#define KEYS_BOTH_WINDOW_MS  100u  // both keys down within this time
#define KEYS_BOTH_LONG_MS    1000u // KEV_LONG of KEY_BOTH

#define KEY_FWD  0
#define KEY_BACK 1
#define KEY_BOTH 2 // both keys (KEV_SHORT or KEV_LONG only)

#define KEV_SHORT  1 // released before the long time, no repeat given
#define KEV_LONG   2 // held for the long time (once per press)
#define KEV_REPEAT 3 // held: repeat ticks, rate goes up

typedef struct
{
	uint8_t key;  // KEY_*
	uint8_t kind; // KEV_*
} key_ev_t;

// rawAtBoot: keys held at reset give no event until all keys are released
// (PA0 in service mode).
void keys_init( uint8_t rawAtBoot, uint32_t now );

// Call each main loop pass. Return true and fill ev for one event.
// One held key gives KEV_REPEAT ticks and one KEV_LONG; the user of the
// events uses the kind that it needs. A press of both keys gives only
// KEY_BOTH events. After a both-keys press, or a press of a second key
// while one key is held, no event comes until all keys are released.
bool keys_step( uint8_t raw, uint32_t now, key_ev_t *ev );

// True while a key is down (debounced) or its raw level is still in the
// debounce time (candidate level), so a new press holds a timer before
// its first event (control panel D33).
bool keys_any_down( void );

#endif
