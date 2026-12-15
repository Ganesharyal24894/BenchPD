// Host tests for src/board/display with a fake I2C bus: the retry times with
// no display, at the start and after a lost display.
// Build and run: "make test" in firmware/pps-ctrl/.

#include "board/display.h"
#include "board/i2c_bb.h"
#include "test.h"

static uint32_t s_now;
static uint32_t s_readyMs; // the display answers from this time on
static bool s_lost;        // it does not answer now
static int s_probes;       // address probes of 0x3C
static uint32_t s_probeMs[200];

void i2c_init( void )
{
}

bool i2c_write( uint8_t addr7, const uint8_t *data, uint8_t n )
{
	(void)data;
	if ( addr7 != 0x3C )
		return false;
	if ( n == 0 && s_probes < 200 )
		s_probeMs[s_probes++] = s_now;
	return !s_lost && s_now >= s_readyMs;
}

static gfx_t s_g;

static void start( uint32_t readyMs )
{
	s_now = 0;
	s_readyMs = readyMs;
	s_lost = false;
	s_probes = 0;
	gfx_init( &s_g );
	display_init( 0 );
}

static void run( uint32_t ms )
{
	for ( uint32_t i = 0; i < ms; i++ )
	{
		s_now++;
		display_poll( &s_g, s_now );
	}
}

int main( void )
{
	// Warm start: found at the first try.
	start( 0 );
	CHECK( display_addr() == 0x3C && s_probes == 1 );
	run( 5000 );
	CHECK( s_probes == 1 && s_g.dirty == 0 );

	// Cold start: the display answers some ms later. It is found at the next
	// 50 ms try, and then gets all chunks.
	start( 30 );
	CHECK( display_addr() == 0 );
	run( 49 );
	CHECK( display_addr() == 0 );
	run( 1 );
	CHECK( display_addr() == 0x3C && s_probes == 2 );
	run( 40 );
	CHECK( s_g.dirty == 0 );

	// No display: each 50 ms in the first second, then each 2 s.
	start( 0xFFFFFFFFu );
	run( 10000 );
	int early = 0;
	for ( int i = 1; i < s_probes; i++ )
	{
		uint32_t gap = s_probeMs[i] - s_probeMs[i - 1];
		if ( s_probeMs[i] < DISPLAY_START_MS )
		{
			early++;
			CHECK( gap == DISPLAY_START_RETRY_MS );
		}
		else
			CHECK( gap == DISPLAY_RETRY_MS );
	}
	CHECK( early == 19 && s_probes == 1 + 19 + 4 );

	// A display lost in the first second: the 2 s retry.
	start( 0 );
	run( 100 );
	s_lost = true;
	s_g.dirty = 1;
	run( 1 );
	CHECK( display_addr() == 0 && s_probes == 1 );
	run( 1999 );
	CHECK( s_probes == 1 );
	s_lost = false;
	run( 1 );
	CHECK( s_probes == 2 && display_addr() == 0x3C );
	return test_summary();
}
