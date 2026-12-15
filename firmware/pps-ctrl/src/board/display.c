// SSD1306 128x64 display. See display.h.

#include "board/display.h"
#include "board/i2c_bb.h"

#define CTRL_CMD  0x00u // control byte: command stream
#define CTRL_DATA 0x40u // control byte: data stream

// Init sequence for 128x64 with the internal charge pump: the command
// list of ssd1306_init_array in ch32fun extralibs/ssd1306.h (MIT licence,
// see ../ch32fun/LICENSE), case SSD1306_128X64 (COM pins 0x12). Sent as
// one command stream.
static const uint8_t s_init[] = {
	CTRL_CMD,
	0xAE,       // display off
	0xD5, 0x80, // clock divide ratio
	0xA8, 0x3F, // multiplex ratio: 64 rows
	0xD3, 0x00, // display offset 0
	0x40,       // start line 0
	0x8D, 0x14, // charge pump on
	0x20, 0x00, // horizontal addressing mode
	0xA1,       // segment remap
	0xC8,       // COM scan direction: remapped
	0xDA, 0x12, // COM pins
	0x81, DISPLAY_CONTRAST, // contrast
	0xD9, 0xF1, // pre-charge period
	0xDB, 0x40, // VCOMH level
	0xA4,       // display follows RAM
	0xA6,       // normal (not inverted)
	0xAF,       // display on
};

static uint8_t s_addr;    // 0 = no display
static uint32_t s_tryMs;  // time of the last init attempt
static uint32_t s_startMs; // time of display_init()
static bool s_seen;       // a display answered since then
static bool s_sendAll;    // after an init: send all chunks
static uint8_t s_next;    // next chunk to look at (round robin)
static bool s_dim;        // dim wanted (D57)
static uint8_t s_level;   // contrast in the display now

static bool init_at( uint8_t addr )
{
	return i2c_write( addr, 0, 0 ) && i2c_write( addr, s_init, (uint8_t)sizeof( s_init ) );
}

static void try_init( uint32_t now )
{
	s_tryMs = now;
	s_addr = 0;
	if ( init_at( 0x3C ) )
		s_addr = 0x3C;
	else if ( init_at( 0x3D ) )
		s_addr = 0x3D;
	s_sendAll = s_addr != 0;
	s_seen = s_seen || s_addr != 0;
	s_level = DISPLAY_CONTRAST; // the init sets it
}

void display_init( uint32_t now )
{
	s_startMs = now;
	s_seen = false;
	try_init( now );
}

void display_set_dim( bool dim )
{
	s_dim = dim;
}

uint8_t display_addr( void )
{
	return s_addr;
}

void display_poll( gfx_t *g, uint32_t now )
{
	if ( !s_addr )
	{
		bool start = !s_seen && (uint32_t)( now - s_startMs ) < DISPLAY_START_MS;
		if ( (uint32_t)( now - s_tryMs ) >= ( start ? DISPLAY_START_RETRY_MS : DISPLAY_RETRY_MS ) )
			try_init( now );
		return;
	}
	uint8_t want = s_dim ? DISPLAY_CONTRAST_DIM : DISPLAY_CONTRAST;
	if ( want != s_level )
	{
		// The contrast command only in this pass (D57).
		const uint8_t cmd[] = { CTRL_CMD, 0x81, want };
		if ( i2c_write( s_addr, cmd, (uint8_t)sizeof( cmd ) ) )
			s_level = want;
		else
		{
			s_addr = 0; // display lost: init again later
			s_tryMs = now;
		}
		return;
	}
	if ( s_sendAll )
	{
		g->dirty = 0xFFFFFFFFu; // the display RAM has unknown content
		s_sendAll = false;
	}
	if ( !g->dirty )
		return;

	// The next dirty chunk after the last one sent.
	uint8_t k = s_next;
	while ( !( g->dirty & ( 1u << k ) ) )
		k = (uint8_t)( ( k + 1u ) & 31u );
	s_next = (uint8_t)( ( k + 1u ) & 31u );
	g->dirty &= ~( 1u << k );

	uint8_t page = (uint8_t)( k / GFX_CHUNKS_PER_PAGE );
	uint8_t col = (uint8_t)( ( k % GFX_CHUNKS_PER_PAGE ) * GFX_CHUNK_COLS );
	const uint8_t cmd[] = {
		CTRL_CMD,
		0x21, col, (uint8_t)( col + GFX_CHUNK_COLS - 1u ), // column range
		0x22, page, page,                                // page range
	};
	uint8_t data[1 + GFX_CHUNK_COLS];
	data[0] = CTRL_DATA;
	for ( uint8_t i = 0; i < GFX_CHUNK_COLS; i++ )
		data[1 + i] = g->px[page][col + i];
	if ( !i2c_write( s_addr, cmd, (uint8_t)sizeof( cmd ) ) ||
		!i2c_write( s_addr, data, (uint8_t)sizeof( data ) ) )
	{
		// Display lost: init again later, then send all chunks.
		g->dirty |= 1u << k;
		s_addr = 0;
		s_tryMs = now;
	}
}
