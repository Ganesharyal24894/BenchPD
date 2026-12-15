// Events of the rotary encoder: turns in clicks, short press and hold
// (control panel D62-D65).
//
// The main loop gives the raw switch level, the raw encoder counter and
// the time. No hardware access. Main loop context only.

#ifndef KEYS_H
#define KEYS_H

#include <stdbool.h>
#include <stdint.h>

// Measured on the bench (control panel D65): the counts of one click
// (detent), and the sign of a click to the right. The knob rests where the
// count is a multiple of KEYS_KNOB_COUNTS (A = B; encoder.h gives the
// counter this phase). Change the values only here.
#ifndef KEYS_KNOB_COUNTS
#define KEYS_KNOB_COUNTS 2
#endif
#ifndef KEYS_KNOB_DIR
#define KEYS_KNOB_DIR 1 // 1: right counts up, -1: right counts down
#endif

// Times in ms.
#define KEYS_SAMPLE_MS   5u   // switch level read at most this often
#define KEYS_DEBOUNCE_MS 20u  // a level must stay this long
#define KEYS_LONG_MS     700u // KEV_LONG
#define KEYS_KNOB_STILL_MS 200u // no count for this long: the knob rests in this click

#define KEV_TURN  1 // the knob turned: steps
#define KEV_SHORT 2 // released before the long time
#define KEV_LONG  3 // held for the long time (once per press, not at the release)

typedef struct
{
	uint8_t kind;  // KEV_*
	int16_t steps; // KEV_TURN: clicks since the last one, > 0 = right
} key_ev_t;

// downAtBoot: a switch held at reset (service mode) gives no event until
// its release. countAtBoot: a knob that stands between two clicks gives no
// event when it falls into a click.
void keys_init( bool downAtBoot, uint16_t countAtBoot, uint32_t now );

// Call each main loop pass. Return true and fill ev for one event. All
// clicks since the last call are in one KEV_TURN. Clicks while the switch
// is down or bounces give no event, also not later; nor does a knob that
// moved during a press and springs back after it.
bool keys_step( bool down, uint16_t count, uint32_t now, key_ev_t *ev );

// True while the switch is down or its level is still in the debounce
// time, so a new press holds a timer before its first event (control
// panel D33), and a bounce is not a release.
bool keys_any_down( void );

#endif
