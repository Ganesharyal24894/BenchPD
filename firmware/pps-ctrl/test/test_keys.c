// Host tests for src/app/keys: debounce, short, long, repeat, both keys,
// keys held at boot and the time wrap at 2^32 ms.
// Build and run: "make test" in firmware/pps-ctrl/.

#include "app/keys.h"
#include "test.h"

#define F KEYS_RAW_FWD
#define B KEYS_RAW_BACK

#define MAX_EV 200

static uint32_t s_t; // time now
static key_ev_t s_ev[MAX_EV];
static uint32_t s_evMs[MAX_EV];
static int s_nev;

static void start( uint8_t rawAtBoot, uint32_t t )
{
	s_t = t;
	s_nev = 0;
	keys_init( rawAtBoot, s_t );
}

// Hold raw for ms, one keys_step() per ms. Record the events.
static void hold( uint8_t raw, uint32_t ms )
{
	for ( uint32_t i = 0; i < ms; i++ )
	{
		key_ev_t ev;
		if ( keys_step( raw, s_t, &ev ) && s_nev < MAX_EV )
		{
			s_ev[s_nev] = ev;
			s_evMs[s_nev] = s_t;
			s_nev++;
		}
		s_t++;
	}
}

static int count( uint8_t key, uint8_t kind )
{
	int n = 0;
	for ( int i = 0; i < s_nev; i++ )
		n += s_ev[i].key == key && s_ev[i].kind == kind;
	return n;
}

static bool only( uint8_t key, uint8_t kind )
{
	return s_nev == 1 && s_ev[0].key == key && s_ev[0].kind == kind;
}

static void test_debounce_short( void )
{
	// Bounce shorter than the debounce time: no event.
	start( 0, 1000 );
	for ( int i = 0; i < 5; i++ )
	{
		hold( F, 10 );
		hold( 0, 5 );
	}
	hold( 0, 200 );
	CHECK( s_nev == 0 );

	// Short press of each key: one KEV_SHORT on the release.
	start( 0, 1000 );
	hold( F, 100 );
	CHECK( s_nev == 0 );
	hold( 0, 50 );
	CHECK( only( KEY_FWD, KEV_SHORT ) );
	s_nev = 0;
	hold( B, 100 );
	hold( 0, 50 );
	CHECK( only( KEY_BACK, KEV_SHORT ) );

	// A short gap in a held key (bounce at the contact) is no release.
	s_nev = 0;
	hold( F, 200 );
	hold( 0, 10 );
	hold( F, 100 );
	CHECK( s_nev == 0 );
	hold( 0, 50 );
	CHECK( only( KEY_FWD, KEV_SHORT ) );
}

static void test_long_repeat( void )
{
	// Hold: repeat ticks from 500 ms, one KEV_LONG at 700 ms, no SHORT.
	start( 0, 1000 );
	hold( F, 1000 );
	CHECK( count( KEY_FWD, KEV_LONG ) == 1 );
	CHECK( count( KEY_FWD, KEV_SHORT ) == 0 );
	CHECK( count( KEY_BACK, KEV_REPEAT ) == 0 && count( KEY_FWD, KEV_REPEAT ) >= 3 );
	// The press is seen after the debounce time (time 1020).
	CHECK( s_ev[0].kind == KEV_REPEAT && s_evMs[0] == 1000 + KEYS_DEBOUNCE_MS + KEYS_REPEAT_START_MS );
	for ( int i = 0; i < s_nev; i++ )
		if ( s_ev[i].kind == KEV_LONG )
			CHECK( s_evMs[i] == 1000 + KEYS_DEBOUNCE_MS + KEYS_LONG_MS );
	hold( 0, 100 );
	CHECK( count( KEY_FWD, KEV_SHORT ) == 0 && count( KEY_FWD, KEV_LONG ) == 1 );

	// Repeat rate: 150 ms, then 50 ms after 2 s of repeat.
	start( 0, 5000 );
	hold( B, 4000 );
	uint32_t first = 0, prev = 0;
	int slow = 0, fast = 0, other = 0, n = 0;
	for ( int i = 0; i < s_nev; i++ )
	{
		if ( s_ev[i].kind != KEV_REPEAT )
			continue;
		CHECK( s_ev[i].key == KEY_BACK );
		if ( n == 0 )
			first = s_evMs[i];
		else
		{
			uint32_t gap = s_evMs[i] - prev;
			if ( gap == KEYS_REPEAT_MS && s_evMs[i] - first <= KEYS_REPEAT_FAST_AFTER_MS + KEYS_REPEAT_MS )
				slow++;
			else if ( gap == KEYS_REPEAT_FAST_MS && prev - first >= KEYS_REPEAT_FAST_AFTER_MS )
				fast++;
			else
				other++;
		}
		prev = s_evMs[i];
		n++;
	}
	CHECK( first == 5000 + KEYS_DEBOUNCE_MS + KEYS_REPEAT_START_MS );
	CHECK( slow >= 13 && fast >= 25 && other == 0 );

	// Released after a repeat but before the long time: no SHORT.
	start( 0, 1000 );
	hold( F, 600 );
	CHECK( only( KEY_FWD, KEV_REPEAT ) );
	hold( 0, 100 );
	CHECK( s_nev == 1 );
}

static void test_both( void )
{
	// Both keys briefly (second key 50 ms later): one KEY_BOTH short.
	start( 0, 1000 );
	hold( F, 50 );
	hold( F | B, 200 );
	CHECK( s_nev == 0 );
	hold( 0, 50 );
	CHECK( only( KEY_BOTH, KEV_SHORT ) );

	// Both keys held 1 s: one KEY_BOTH long, no single-key event.
	start( 0, 1000 );
	hold( F | B, 3000 );
	CHECK( only( KEY_BOTH, KEV_LONG ) );
	CHECK( s_evMs[0] == 1000 + KEYS_DEBOUNCE_MS + KEYS_BOTH_LONG_MS );
	hold( 0, 100 );
	CHECK( s_nev == 1 );

	// After a both-keys press, one key stays down: no event until all keys
	// are up. Then a new press works.
	start( 0, 1000 );
	hold( B, 30 );
	hold( F | B, 100 );
	hold( F, 2000 );
	CHECK( only( KEY_BOTH, KEV_SHORT ) );
	hold( 0, 50 );
	CHECK( s_nev == 1 );
	hold( F, 100 );
	hold( 0, 50 );
	CHECK( s_nev == 2 && s_ev[1].key == KEY_FWD && s_ev[1].kind == KEV_SHORT );

	// Same after a both-keys long press.
	start( 0, 1000 );
	hold( F | B, 1200 );
	hold( B, 2000 );
	CHECK( only( KEY_BOTH, KEV_LONG ) );

	// The second key too late (after 100 ms): the press ends with no event.
	start( 0, 1000 );
	hold( F, 300 );
	hold( F | B, 2000 );
	hold( F, 1000 );
	hold( 0, 50 );
	CHECK( s_nev == 0 );
	// Just inside the window: both keys.
	start( 0, 1000 );
	hold( F, KEYS_BOTH_WINDOW_MS );
	hold( F | B, 100 );
	hold( 0, 50 );
	CHECK( only( KEY_BOTH, KEV_SHORT ) );
}

static void test_boot_wrap( void )
{
	// Key held at boot (service mode): no event until released.
	start( B, 1000 );
	hold( B, 3000 );
	hold( 0, 100 );
	CHECK( s_nev == 0 );
	hold( B, 100 );
	hold( 0, 50 );
	CHECK( only( KEY_BACK, KEV_SHORT ) );

	// Both keys held at boot, then one released, then the other.
	start( F | B, 1000 );
	hold( F | B, 1500 );
	hold( F, 1500 );
	hold( 0, 100 );
	CHECK( s_nev == 0 );

	// Time wrap at 2^32 ms: short, long and repeat work across it.
	start( 0, 0xFFFFFF00u );
	hold( F, 100 );
	hold( 0, 50 );
	CHECK( only( KEY_FWD, KEV_SHORT ) );
	start( 0, 0xFFFFFE00u );
	hold( F, 1000 );
	CHECK( count( KEY_FWD, KEV_LONG ) == 1 );
	CHECK( s_ev[0].kind == KEV_REPEAT && s_evMs[0] == 0xFFFFFE00u + KEYS_DEBOUNCE_MS + KEYS_REPEAT_START_MS );
	int longAt = -1;
	for ( int i = 0; i < s_nev; i++ )
		if ( s_ev[i].kind == KEV_LONG )
			longAt = i;
	CHECK( longAt > 0 && s_evMs[longAt] == (uint32_t)( 0xFFFFFE00u + KEYS_DEBOUNCE_MS + KEYS_LONG_MS ) );
	CHECK( count( KEY_FWD, KEV_REPEAT ) == 4 ); // 520, 670, 820, 970 ms
	start( 0, 0xFFFFFF80u );
	hold( F | B, 1200 );
	CHECK( only( KEY_BOTH, KEV_LONG ) );
}

// keys_any_down(): debounced or candidate level (control panel D33).
static void test_any_down( void )
{
	start( 0, 1000 );
	hold( 0, 10 );
	CHECK( !keys_any_down() );
	hold( F, 1 ); // sampled: candidate level, not yet debounced
	CHECK( keys_any_down() );
	hold( F, 30 );
	CHECK( keys_any_down() );
	hold( 0, 1 ); // released: the candidate is up, the debounced level still down
	CHECK( keys_any_down() );
	hold( 0, 30 );
	CHECK( !keys_any_down() );
	// A bounce shorter than the debounce time: down while it lasts.
	hold( B, 5 );
	CHECK( keys_any_down() );
	hold( 0, 30 );
	CHECK( !keys_any_down() && s_nev == 1 );
	// Keys held at boot: down.
	start( B, 1000 );
	CHECK( keys_any_down() );
}

int main( void )
{
	test_any_down();
	test_debounce_short();
	test_long_repeat();
	test_both();
	test_boot_wrap();
	return test_summary();
}
