// Key events from the two buttons. See keys.h.

#include "app/keys.h"

#define RAW_MASK ( KEYS_RAW_FWD | KEYS_RAW_BACK )

#define PRESS_NONE   0
#define PRESS_SINGLE 1
#define PRESS_BOTH   2

static uint8_t s_stable;     // debounced keys
static uint8_t s_cand;       // raw level that is being timed
static uint32_t s_candMs[2]; // time when each key got its candidate level
static uint32_t s_sampleMs;  // time of the last raw sample
static bool s_waitAllUp;     // no new press until all keys are up

static uint8_t s_press;   // PRESS_*
static uint8_t s_key;     // KEY_FWD or KEY_BACK (PRESS_SINGLE)
static uint32_t s_pressMs; // time of the press (both keys: of the second key)
static bool s_long;       // KEV_LONG given for this press
static bool s_repeated;   // KEV_REPEAT given for this press
static uint32_t s_repeatMs;      // time of the first KEV_REPEAT
static uint32_t s_nextRepeatMs;  // time of the next KEV_REPEAT

static uint8_t key_mask( uint8_t key )
{
	return key == KEY_FWD ? KEYS_RAW_FWD : KEYS_RAW_BACK;
}

static void debounce( uint8_t raw, uint32_t now )
{
	for ( uint8_t i = 0; i < 2u; i++ )
	{
		uint8_t m = (uint8_t)( 1u << i );
		if ( ( raw & m ) != ( s_cand & m ) )
		{
			s_cand ^= m;
			s_candMs[i] = now;
		}
		else if ( ( s_cand & m ) != ( s_stable & m ) && (uint32_t)( now - s_candMs[i] ) >= KEYS_DEBOUNCE_MS )
			s_stable ^= m;
	}
}

static bool give( key_ev_t *ev, uint8_t key, uint8_t kind )
{
	ev->key = key;
	ev->kind = kind;
	return true;
}

void keys_init( uint8_t rawAtBoot, uint32_t now )
{
	s_stable = (uint8_t)( rawAtBoot & RAW_MASK );
	s_cand = s_stable;
	s_candMs[0] = now;
	s_candMs[1] = now;
	s_sampleMs = now - KEYS_SAMPLE_MS;
	s_waitAllUp = s_stable != 0;
	s_press = PRESS_NONE;
}

bool keys_any_down( void )
{
	return ( s_stable | s_cand ) != 0;
}

bool keys_step( uint8_t raw, uint32_t now, key_ev_t *ev )
{
	if ( (uint32_t)( now - s_sampleMs ) >= KEYS_SAMPLE_MS )
	{
		s_sampleMs = now;
		debounce( (uint8_t)( raw & RAW_MASK ), now );
	}
	uint8_t down = s_stable;

	if ( s_waitAllUp )
	{
		if ( down == 0 )
			s_waitAllUp = false;
		return false;
	}

	switch ( s_press )
	{
	case PRESS_NONE:
		if ( down == 0 )
			return false;
		s_pressMs = now;
		s_long = false;
		s_repeated = false;
		if ( down == RAW_MASK )
		{
			s_press = PRESS_BOTH;
			return false;
		}
		s_press = PRESS_SINGLE;
		s_key = down == KEYS_RAW_FWD ? KEY_FWD : KEY_BACK;
		s_nextRepeatMs = now + KEYS_REPEAT_START_MS;
		return false;

	case PRESS_SINGLE:
	{
		uint8_t m = key_mask( s_key );
		if ( !( down & m ) )
		{
			// Released. A key that is still down waits for all keys up.
			s_press = PRESS_NONE;
			s_waitAllUp = down != 0;
			if ( !s_long && !s_repeated )
				return give( ev, s_key, KEV_SHORT );
			return false;
		}
		if ( down & (uint8_t)~m )
		{
			// Second key: a both-keys press if it comes soon enough and no
			// event of the first key went out. Else the press ends here.
			if ( !s_long && !s_repeated && (uint32_t)( now - s_pressMs ) <= KEYS_BOTH_WINDOW_MS )
			{
				s_press = PRESS_BOTH;
				s_pressMs = now;
				return false;
			}
			s_press = PRESS_NONE;
			s_waitAllUp = true;
			return false;
		}
		if ( !s_long && (uint32_t)( now - s_pressMs ) >= KEYS_LONG_MS )
		{
			s_long = true;
			return give( ev, s_key, KEV_LONG );
		}
		if ( (int32_t)( now - s_nextRepeatMs ) >= 0 )
		{
			if ( !s_repeated )
				s_repeatMs = now;
			s_repeated = true;
			bool fast = (uint32_t)( now - s_repeatMs ) >= KEYS_REPEAT_FAST_AFTER_MS;
			s_nextRepeatMs = now + ( fast ? KEYS_REPEAT_FAST_MS : KEYS_REPEAT_MS );
			return give( ev, s_key, KEV_REPEAT );
		}
		return false;
	}

	default: // PRESS_BOTH
		if ( down != RAW_MASK )
		{
			s_press = PRESS_NONE;
			s_waitAllUp = down != 0;
			if ( !s_long )
				return give( ev, KEY_BOTH, KEV_SHORT );
			return false;
		}
		if ( !s_long && (uint32_t)( now - s_pressMs ) >= KEYS_BOTH_LONG_MS )
		{
			s_long = true;
			return give( ev, KEY_BOTH, KEV_LONG );
		}
		return false;
	}
}
