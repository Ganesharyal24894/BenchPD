// Events of the rotary encoder. See keys.h.

#include "app/keys.h"

// 1 count per click has no room for a hysteresis: a bounce would be a step.
_Static_assert( KEYS_KNOB_COUNTS >= 2 && 65536 % KEYS_KNOB_COUNTS == 0, "counts per click" );
_Static_assert( KEYS_KNOB_DIR == 1 || KEYS_KNOB_DIR == -1, "direction of a click" );

// Hysteresis: a click counts when the knob is more than half a click away
// from its rest position (2 counts per click: at count 2, the next rest; 4:
// at count 3). The rest position then moves one click, so a click back
// needs 2 counts the other way. A bounce around one edge is 1 count and a
// stop at half a click is not more than half: both give no click.
#define CLICK_AT ( KEYS_KNOB_COUNTS / 2 + 1 )

// Rest position, a multiple of KEYS_KNOB_COUNTS. Normally s_lo = s_hi. They
// differ when it is not sure in which click the knob rests: at boot between
// two clicks, and after a press that moved the knob (it can spring back).
// Between them the knob gives no step.
static uint16_t s_lo;
static uint16_t s_hi;
static uint16_t s_count;     // last raw count
static uint32_t s_countMs;   // time of its last change, or of the release
static bool s_held;          // the switch was down in the last pass

static bool s_stable;        // debounced switch, true = down
static bool s_cand;          // raw level that is being timed
static bool s_bounce;        // the raw level changed less than the debounce time ago
static uint32_t s_candMs;    // time when the switch got its raw level
static uint32_t s_sampleMs;  // time of the last sample

static bool s_press;         // in a press
static bool s_long;          // no KEV_SHORT at the release of this press
static uint32_t s_pressMs;   // time of the press

// The differences of counts are modulo 2^16, so the counter can wrap.
static int diff( uint16_t a, uint16_t b )
{
	return (int16_t)( a - b );
}

// Make the range from s_lo to s_hi include the clicks around count.
static void knob_include( uint16_t count )
{
	uint16_t off = count % KEYS_KNOB_COUNTS;
	uint16_t lo = (uint16_t)( count - off );
	uint16_t hi = off ? (uint16_t)( lo + KEYS_KNOB_COUNTS ) : lo;
	if ( diff( lo, s_lo ) < 0 )
		s_lo = lo;
	if ( diff( hi, s_hi ) > 0 )
		s_hi = hi;
}

// Clicks since the last call, > 0 = the counter went up.
static int knob( uint16_t count, uint32_t now )
{
	if ( count != s_count )
	{
		s_count = count;
		s_countMs = now;
	}
	else if ( s_lo != s_hi && count % KEYS_KNOB_COUNTS == 0 &&
		(uint32_t)( now - s_countMs ) >= KEYS_KNOB_STILL_MS )
		s_lo = s_hi = count; // it stands still in a click: that is the rest
	int n = 0;
	int up = diff( count, s_hi ), dn = diff( s_lo, count );
	if ( up >= CLICK_AT )
	{
		n = ( up + KEYS_KNOB_COUNTS - CLICK_AT ) / KEYS_KNOB_COUNTS;
		s_lo = s_hi = (uint16_t)( s_hi + n * KEYS_KNOB_COUNTS );
	}
	else if ( dn >= CLICK_AT )
	{
		n = -( ( dn + KEYS_KNOB_COUNTS - CLICK_AT ) / KEYS_KNOB_COUNTS );
		s_lo = s_hi = (uint16_t)( s_lo + n * KEYS_KNOB_COUNTS );
	}
	return n;
}

static void debounce( bool down, uint32_t now )
{
	if ( down != s_cand )
	{
		s_cand = down;
		s_candMs = now;
		s_bounce = true;
	}
	else if ( s_bounce && (uint32_t)( now - s_candMs ) >= KEYS_DEBOUNCE_MS )
	{
		s_bounce = false;
		s_stable = down;
	}
}

static bool give( key_ev_t *ev, uint8_t kind, int steps )
{
	ev->kind = kind;
	ev->steps = (int16_t)steps;
	return true;
}

void keys_init( bool downAtBoot, uint16_t countAtBoot, uint32_t now )
{
	s_lo = s_hi = (uint16_t)( countAtBoot - countAtBoot % KEYS_KNOB_COUNTS );
	knob_include( countAtBoot );
	s_count = countAtBoot;
	s_countMs = now;
	s_held = downAtBoot;
	s_stable = downAtBoot;
	s_cand = downAtBoot;
	s_bounce = false;
	s_candMs = now;
	s_sampleMs = now - KEYS_SAMPLE_MS;
	s_press = downAtBoot;
	s_long = downAtBoot; // a switch held at reset: no event
	s_pressMs = now;
}

bool keys_any_down( void )
{
	return s_cand || s_bounce;
}

bool keys_step( bool down, uint16_t count, uint32_t now, key_ev_t *ev )
{
	// The knob. No clicks from the first low level of the switch to the end
	// of its release: a press moves the knob, and that must not change the
	// value that the press saves.
	if ( down || keys_any_down() )
		s_held = true;
	else
	{
		if ( s_held )
		{
			s_held = false;
			s_countMs = now;
			knob_include( count ); // it can still spring back
		}
		int n = knob( count, now );
		if ( n )
			return give( ev, KEV_TURN, KEYS_KNOB_DIR * n );
	}

	if ( (uint32_t)( now - s_sampleMs ) >= KEYS_SAMPLE_MS )
	{
		s_sampleMs = now;
		debounce( down, now );
	}
	if ( !s_stable )
	{
		bool released = s_press && !s_long;
		s_press = false;
		return released ? give( ev, KEV_SHORT, 0 ) : false;
	}
	if ( !s_press )
	{
		s_press = true;
		s_long = false;
		s_pressMs = now;
	}
	else if ( !s_long && (uint32_t)( now - s_pressMs ) >= KEYS_LONG_MS )
	{
		s_long = true;
		return give( ev, KEV_LONG, 0 );
	}
	return false;
}
