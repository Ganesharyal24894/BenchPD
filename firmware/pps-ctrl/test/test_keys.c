// Host tests for src/app/keys: clicks of the encoder (counter wrap, many
// clicks in one pass, hysteresis, rest position), short press, hold, a
// switch held at boot and the time wrap at 2^32 ms.
// Build and run: "make test" in firmware/pps-ctrl/. It runs a second time
// with other values of KEYS_KNOB_COUNTS and KEYS_KNOB_DIR, so no test
// may assume 2 counts per click or "right counts up".

#include "app/keys.h"
#include "test.h"

#define C  KEYS_KNOB_COUNTS
#define R  ( KEYS_KNOB_DIR )         // one count to the right
#define CLICK ( KEYS_KNOB_DIR * C )  // counts of one click to the right

#define UP   false
#define DOWN true

#define MAX_EV 200

static uint32_t s_t;     // time now
static uint16_t s_count; // raw counter
static key_ev_t s_ev[MAX_EV];
static uint32_t s_evMs[MAX_EV];
static int s_nev;

static void start( bool downAtBoot, uint16_t count, uint32_t t )
{
	s_t = t;
	s_count = count;
	s_nev = 0;
	keys_init( downAtBoot, s_count, s_t );
}

// Hold the switch level for ms, one keys_step() per ms. Record the events.
static void run( bool down, uint32_t ms )
{
	for ( uint32_t i = 0; i < ms; i++ )
	{
		key_ev_t ev;
		if ( keys_step( down, s_count, s_t, &ev ) && s_nev < MAX_EV )
		{
			s_ev[s_nev] = ev;
			s_evMs[s_nev] = s_t;
			s_nev++;
		}
		s_t++;
	}
}

// Move the counter by d counts in one pass, then wait ms.
static void move( int d, uint32_t ms )
{
	s_count = (uint16_t)( s_count + d );
	run( UP, ms );
}

// The same, one count each ms1.
static void creep( int d, uint32_t ms1 )
{
	for ( ; d > 0; d-- )
		move( 1, ms1 );
	for ( ; d < 0; d++ )
		move( -1, ms1 );
}

// Move the counter by d counts with the switch down, one count each ms1.
static void creep_down( int d, uint32_t ms1 )
{
	for ( int i = 0; i < ( d < 0 ? -d : d ); i++ )
	{
		s_count = (uint16_t)( s_count + ( d < 0 ? -1 : 1 ) );
		run( DOWN, ms1 );
	}
}

static int count_turns( void )
{
	int n = 0;
	for ( int i = 0; i < s_nev; i++ )
		n += s_ev[i].kind == KEV_TURN;
	return n;
}

static int steps( void ) // sum of all KEV_TURN steps
{
	int n = 0;
	for ( int i = 0; i < s_nev; i++ )
		if ( s_ev[i].kind == KEV_TURN )
			n += s_ev[i].steps;
	return n;
}

static bool only( uint8_t kind )
{
	return s_nev == 1 && s_ev[0].kind == kind;
}

// ---------------------------------------------------------------- knob

static void test_clicks( void )
{
	// One click each way, count by count: one event, right is positive.
	start( UP, 1000, 1000 );
	run( UP, 100 );
	CHECK( s_nev == 0 );
	creep( CLICK, 3 );
	CHECK( only( KEV_TURN ) && s_ev[0].steps == 1 );
	s_nev = 0;
	creep( -CLICK, 3 );
	CHECK( only( KEV_TURN ) && s_ev[0].steps == -1 );
	s_nev = 0;
	creep( -CLICK, 3 );
	CHECK( only( KEV_TURN ) && s_ev[0].steps == -1 );

	// Many clicks in one pass: one event with all clicks.
	start( UP, 1000, 1000 );
	move( 25 * CLICK, 1 );
	CHECK( only( KEV_TURN ) && s_ev[0].steps == 25 );
	s_nev = 0;
	move( -40 * CLICK, 1 );
	CHECK( only( KEV_TURN ) && s_ev[0].steps == -40 );
	run( UP, 2000 );
	CHECK( s_nev == 1 );

	// A fast turn that the passes cut at any place: no click is lost.
	start( UP, 1000, 1000 );
	for ( int i = 0; i < 60; i++ )
		move( 7 * R, 1 );
	CHECK( steps() == 420 / C );
	run( UP, 1000 );
	for ( int i = 0; i < 60; i++ )
		move( -7 * R, 1 );
	CHECK( steps() == 0 );
}

static void test_counter_wrap( void )
{
	// Up through 0xFFFF -> 0 and down through 0 -> 0xFFFF, in one pass and
	// count by count.
	for ( int dir = -1; dir <= 1; dir += 2 )
	{
		start( UP, dir > 0 ? 0xFFFCu : 4u, 1000 );
		move( dir * 5 * C, 1 );
		CHECK( only( KEV_TURN ) && s_ev[0].steps == dir * 5 * R );
		start( UP, dir > 0 ? 0xFFFCu : 4u, 1000 );
		creep( dir * 5 * C, 2 );
		CHECK( s_nev == 5 && steps() == dir * 5 * R );
		creep( -dir * 5 * C, 2 );
		CHECK( s_nev == 10 && steps() == 0 );
	}
	// Two full rounds of the counter, 100 clicks per pass.
	start( UP, 0, 1000 );
	int n = 2 * 65536 / ( 100 * C );
	for ( int i = 0; i < n; i++ )
		move( 100 * CLICK, 1 );
	CHECK( s_nev == ( n < MAX_EV ? n : MAX_EV ) && s_ev[s_nev - 1].steps == 100 );
}

static void test_hysteresis( void )
{
	// Bounce around each edge of a click, each way: at most the one click of
	// the movement, never a step back.
	for ( int dir = -1; dir <= 1; dir += 2 )
		for ( int edge = 1; edge <= C; edge++ )
		{
			start( UP, 500, 1000 );
			creep( dir * ( edge - 1 ), 2 );
			for ( int i = 0; i < 50; i++ )
			{
				move( dir, 1 );
				move( -dir, 1 );
			}
			creep( dir * ( C - edge + 1 ), 2 );
			CHECK( only( KEV_TURN ) && s_ev[0].steps == dir * R );
			// Bounce on the last edge after the click.
			for ( int i = 0; i < 50; i++ )
			{
				move( -dir, 1 );
				move( dir, 1 );
			}
			CHECK( s_nev == 1 );
		}

	// A rest at half a click, long or short, and back: no click. The knob
	// then goes on to the next click: one click.
	start( UP, 500, 1000 );
	creep( CLICK / 2, 5 );
	run( UP, 3000 );
	CHECK( s_nev == 0 );
	creep( -CLICK / 2, 5 );
	run( UP, 3000 );
	CHECK( s_nev == 0 );
	creep( CLICK / 2, 5 );
	run( UP, 3000 );
	creep( CLICK - CLICK / 2, 5 );
	run( UP, 3000 );
	CHECK( only( KEV_TURN ) && s_ev[0].steps == 1 );
	// The same the other way, from the new place.
	s_nev = 0;
	creep( -CLICK / 2, 5 );
	run( UP, 3000 );
	CHECK( s_nev == 0 );
	creep( -( CLICK - CLICK / 2 ), 5 );
	run( UP, 3000 );
	CHECK( only( KEV_TURN ) && s_ev[0].steps == -1 );
}

// The rest position at boot.
static void test_rest( void )
{
	for ( int c0 = -2 * C; c0 < 2 * C; c0++ )
		for ( int dir = -1; dir <= 1; dir += 2 )
		{
			start( UP, (uint16_t)c0, 1000 );
			int off = ( c0 + 2 * C ) % C; // counts above a rest position
			if ( off )
			{
				// Between two clicks: a bounce there and the fall into the click
				// on either side give no event.
				for ( int i = 0; i < 20; i++ )
				{
					move( dir, 1 );
					move( -dir, 1 );
				}
				CHECK( s_nev == 0 );
				creep( dir > 0 ? C - off : -off, 2 );
				run( UP, 1000 );
				CHECK( s_nev == 0 );
			}
			// Then each click gives one event, also at a change of direction.
			for ( int i = 0; i < 6; i++ )
			{
				s_nev = 0;
				int d = i & 1 ? -dir : dir;
				creep( d * CLICK, 5 );
				run( UP, 100 );
				CHECK( only( KEV_TURN ) && s_ev[0].steps == d );
			}
		}
}

// ---------------------------------------------------------------- switch

static void test_debounce_short( void )
{
	// Bounce shorter than the debounce time: no event.
	start( UP, 0, 1000 );
	for ( int i = 0; i < 5; i++ )
	{
		run( DOWN, 10 );
		run( UP, 5 );
	}
	run( UP, 200 );
	CHECK( s_nev == 0 );

	// Short press: one KEV_SHORT on the release.
	start( UP, 0, 1000 );
	run( DOWN, 100 );
	CHECK( s_nev == 0 );
	run( UP, 50 );
	CHECK( only( KEV_SHORT ) );

	// A short gap in a held switch (bounce at the contact) is no release.
	s_nev = 0;
	run( DOWN, 200 );
	run( UP, 10 );
	run( DOWN, 100 );
	CHECK( s_nev == 0 );
	run( UP, 50 );
	CHECK( only( KEV_SHORT ) );
}

static void test_long( void )
{
	// Hold: one KEV_LONG at 700 ms (after the debounce time), nothing more
	// while it is held, and nothing at the release.
	start( UP, 0, 1000 );
	run( DOWN, 5000 );
	CHECK( only( KEV_LONG ) );
	CHECK( s_evMs[0] == 1000 + KEYS_DEBOUNCE_MS + KEYS_LONG_MS );
	run( UP, 1000 );
	CHECK( s_nev == 1 );
	// The next press works.
	run( DOWN, 100 );
	run( UP, 50 );
	CHECK( s_nev == 2 && s_ev[1].kind == KEV_SHORT );
	// Just below the long time: short.
	start( UP, 0, 1000 );
	run( DOWN, KEYS_LONG_MS );
	run( UP, 50 );
	CHECK( only( KEV_SHORT ) );
}

static void test_press_and_turn( void )
{
	// A turn, then a press during the turn: the clicks before the press
	// count. The clicks from the first low level of the switch do not, and
	// they do not come later. The press keeps its meaning.
	start( UP, 100, 1000 );
	move( 2 * CLICK, 1 );
	s_count = (uint16_t)( s_count + CLICK );
	run( DOWN, 100 ); // this click came in the first pass of the press
	s_count = (uint16_t)( s_count + 3 * CLICK );
	run( DOWN, 100 );
	run( UP, 1000 );
	CHECK( s_nev == 2 && s_ev[0].kind == KEV_TURN && s_ev[0].steps == 2 && s_ev[1].kind == KEV_SHORT );
	// The rest position followed: the next click counts once.
	creep( CLICK, 5 );
	CHECK( s_nev == 3 && s_ev[2].steps == 1 );
	// The same with a hold.
	s_nev = 0;
	run( DOWN, 300 );
	s_count = (uint16_t)( s_count - 5 * CLICK );
	run( DOWN, 1000 );
	s_count = (uint16_t)( s_count + CLICK );
	run( DOWN, 100 );
	run( UP, 1000 );
	CHECK( only( KEV_LONG ) );
	creep( -CLICK, 5 );
	CHECK( s_nev == 2 && s_ev[1].steps == -1 );
	// A press can move the knob by one count: no click.
	s_nev = 0;
	s_count = (uint16_t)( s_count + 1 );
	run( DOWN, 100 );
	s_count = (uint16_t)( s_count - 1 );
	run( UP, 100 );
	CHECK( only( KEV_SHORT ) );
}

// A click at any time from the closing of the switch to the end of its
// release gives no step, so the press saves the value that the user saw.
static void test_click_in_press( void )
{
	for ( int dir = -1; dir <= 1; dir += 2 )
	{
		for ( uint32_t t = 0; t <= 40; t++ )
		{
			start( UP, 100, 1000 );
			run( DOWN, t );
			s_count = (uint16_t)( s_count + dir * CLICK );
			run( DOWN, 100 );
			run( UP, 1000 );
			CHECK( count_turns() == 0 && only( KEV_SHORT ) );
		}
		// In the debounce time of the release.
		for ( uint32_t t = 0; t < KEYS_DEBOUNCE_MS; t++ )
		{
			start( UP, 100, 1000 );
			run( DOWN, 100 );
			run( UP, t );
			move( dir * CLICK, 1000 );
			CHECK( only( KEV_SHORT ) );
		}
		// After it, a knob that did not move in the press counts at once.
		start( UP, 100, 1000 );
		run( DOWN, 100 );
		run( UP, KEYS_DEBOUNCE_MS + KEYS_SAMPLE_MS + 1 );
		for ( int i = 0; i < 5; i++ )
			creep( dir * CLICK, 3 );
		CHECK( s_nev == 6 && s_ev[0].kind == KEV_SHORT && steps() == 5 * dir );
	}
}

// A press moves the knob by m counts; it springs back after the release, or
// it stays in the next click. No step for that movement; then each click
// counts once, each way.
static void test_spring_back( void )
{
	for ( int dir = -1; dir <= 1; dir += 2 )
		for ( int m = 1; m <= 2 * C; m++ )
			for ( uint32_t back = 30; back <= 190; back += 40 )
				for ( int next = -1; next <= 1; next += 2 )
				{
					start( UP, 100, 1000 );
					run( DOWN, 50 );
					creep_down( dir * m, 3 );
					run( DOWN, 50 );
					run( UP, back );
					creep( -dir * m, 2 );
					run( UP, 1000 );
					CHECK( only( KEV_SHORT ) );
					creep( next * CLICK, 3 );
					CHECK( s_nev == 2 && s_ev[1].steps == next );
				}
	for ( int dir = -1; dir <= 1; dir += 2 )
		for ( int next = -1; next <= 1; next += 2 )
		{
			start( UP, 100, 1000 );
			run( DOWN, 50 );
			creep_down( dir * CLICK, 3 );
			run( DOWN, 50 );
			run( UP, 1000 );
			CHECK( only( KEV_SHORT ) );
			creep( next * CLICK, 3 );
			creep( next * CLICK, 3 );
			CHECK( s_nev == 3 && steps() == 2 * next );
		}
}

// Long stops between two clicks never move the rest position: no false step
// later, also one click apart (review, rest2).
static void test_stops_between( void )
{
	for ( int dir = -1; dir <= 1; dir += 2 )
	{
		start( UP, 100, 1000 );
		creep( dir * C / 2, 5 );
		run( UP, 3000 );
		creep( dir * C, 5 );
		run( UP, 3000 ); // again between two clicks, one click on
		creep( -dir * C / 2, 5 );
		run( UP, 3000 );
		CHECK( only( KEV_TURN ) && s_ev[0].steps == dir * R );
		for ( int i = 0; i < 10; i++ )
		{
			move( -dir, 300 ); // jitter of 1 count
			move( dir, 300 );
			move( dir, 300 );
			move( -dir, 300 );
		}
		CHECK( s_nev == 1 );
		creep( dir * C, 5 );
		creep( dir * C, 5 );
		CHECK( s_nev == 3 && steps() == 3 * dir * R );
	}
	// Boot between two clicks: a bounce to one side, then the fall to the
	// other side.
	for ( int dir = -1; dir <= 1; dir += 2 )
	{
		start( UP, (uint16_t)( 100 + C / 2 ), 1000 );
		creep( dir * C / 2, 2 );
		creep( -dir * C, 2 );
		run( UP, 1000 );
		CHECK( s_nev == 0 );
		creep( dir * C, 5 );
		CHECK( s_nev == 1 && s_ev[0].steps == dir * R );
	}
}

static void test_boot_wrap( void )
{
	// Switch held at boot (service mode): no event until released, also
	// for turns. Then it works.
	start( DOWN, 100, 1000 );
	run( DOWN, 3000 );
	s_count = (uint16_t)( s_count + 2 * CLICK );
	run( DOWN, 100 );
	run( UP, 100 );
	CHECK( s_nev == 0 );
	run( DOWN, 100 );
	run( UP, 50 );
	CHECK( only( KEV_SHORT ) );
	creep( CLICK, 2 );
	CHECK( s_nev == 2 && s_ev[1].steps == 1 );
	// Released soon after boot: no event.
	start( DOWN, 0, 1000 );
	run( DOWN, 50 );
	run( UP, 100 );
	CHECK( s_nev == 0 );

	// Time wrap at 2^32 ms: short and long work across it.
	start( UP, 0, 0xFFFFFF80u );
	run( DOWN, 100 );
	run( UP, 50 );
	CHECK( only( KEV_SHORT ) );
	start( UP, 0, 0xFFFFFE00u );
	run( DOWN, 1000 );
	CHECK( only( KEV_LONG ) );
	CHECK( s_evMs[0] == (uint32_t)( 0xFFFFFE00u + KEYS_DEBOUNCE_MS + KEYS_LONG_MS ) );
}

// keys_any_down(): the level or its debounce time (control panel D33).
static void test_any_down( void )
{
	start( UP, 0, 1000 );
	CHECK( !keys_any_down() );
	run( UP, 10 );
	CHECK( !keys_any_down() );
	run( DOWN, 1 ); // sampled: raw level, not yet debounced
	CHECK( keys_any_down() );
	run( DOWN, 30 );
	CHECK( keys_any_down() );
	run( UP, 1 ); // released: the debounced level is still down
	CHECK( keys_any_down() );
	run( UP, 30 );
	CHECK( !keys_any_down() && s_nev == 1 );
	// A bounce shorter than the debounce time: down while it lasts and for
	// the debounce time after it, so a bounce is not a release.
	run( DOWN, 5 );
	CHECK( keys_any_down() );
	run( UP, 10 );
	CHECK( keys_any_down() );
	run( UP, 30 );
	CHECK( !keys_any_down() && s_nev == 1 );
	// A turn is not "down".
	move( CLICK, 1 );
	CHECK( !keys_any_down() && s_nev == 2 );
	// Switch held at boot: down.
	start( DOWN, 0, 1000 );
	CHECK( keys_any_down() );
}

int main( void )
{
	test_clicks();
	test_counter_wrap();
	test_hysteresis();
	test_rest();
	test_debounce_short();
	test_long();
	test_press_and_turn();
	test_click_in_press();
	test_spring_back();
	test_stops_between();
	test_boot_wrap();
	test_any_down();
	return test_summary();
}
