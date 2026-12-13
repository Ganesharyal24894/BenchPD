// User limits record in flash. See settings.h.

#include <stdbool.h>
#include <string.h>

#include "app/ctl.h"
#include "app/settings.h"
#include "lib/crc32.h"

static const flash_port_t *s_port;
static int s_newest = -1;  // page of the newest valid record, -1: none
static uint32_t s_seq;     // its sequence number
static pps_user_t s_saved; // its values
static bool s_haveSaved;
static pps_user_t s_want;  // values to save
static int s_state = SET_SAVED;
static int s_erased = -1; // page erased for the next program, -1: none

static uint32_t get32( const uint8_t *p )
{
	return (uint32_t)p[0] | ( (uint32_t)p[1] << 8 ) | ( (uint32_t)p[2] << 16 ) | ( (uint32_t)p[3] << 24 );
}

static uint16_t get16( const uint8_t *p )
{
	return (uint16_t)( p[0] | ( p[1] << 8 ) );
}

static void put32( uint8_t *p, uint32_t v )
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)( v >> 8 );
	p[2] = (uint8_t)( v >> 16 );
	p[3] = (uint8_t)( v >> 24 );
}

static void put16( uint8_t *p, uint16_t v )
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)( v >> 8 );
}

// Build the 24 record bytes.
static void encode( uint8_t rec[SET_RECORD_BYTES], const pps_user_t *u, uint32_t seq )
{
	memset( rec, 0, SET_RECORD_BYTES );
	put32( rec, SET_MAGIC );
	rec[4] = SET_VERSION;
	rec[5] = u->on ? 1u : 0u;
	put32( rec + 8, seq );
	put16( rec + 12, u->minMv );
	put16( rec + 14, u->maxMv );
	put16( rec + 16, u->maxMa );
	put32( rec + 20, crc32( rec, 20 ) );
}

// Valid record: magic, version 1, CRC, minMv <= maxMv.
static bool decode( const uint8_t *rec, pps_user_t *u, uint32_t *seq )
{
	if ( get32( rec ) != SET_MAGIC || rec[4] != SET_VERSION || get32( rec + 20 ) != crc32( rec, 20 ) )
		return false;
	u->on = ( rec[5] & 1u ) != 0;
	*seq = get32( rec + 8 );
	u->minMv = get16( rec + 12 );
	u->maxMv = get16( rec + 14 );
	u->maxMa = get16( rec + 16 );
	return u->minMv <= u->maxMv;
}

static uint16_t clamp16( uint16_t v, uint16_t lo, uint16_t hi )
{
	return v < lo ? lo : v > hi ? hi : v;
}

static bool same( const pps_user_t *a, const pps_user_t *b )
{
	return a->on == b->on && a->minMv == b->minMv && a->maxMv == b->maxMv && a->maxMa == b->maxMa;
}

void settings_init( const flash_port_t *port )
{
	s_port = port;
	s_newest = -1;
	s_seq = 0;
	s_haveSaved = false;
	s_state = SET_SAVED;
	s_erased = -1;
}

int settings_load( pps_user_t *u )
{
	u->on = false;
	u->minMv = LIM_V_LO;
	u->maxMv = LIM_V_HI;
	u->maxMa = LIM_I_HI;
	s_newest = -1;
	s_haveSaved = false;
	if ( !s_port )
		return SET_LOAD_BLANK;
	bool blank = true;
	pps_user_t best = *u;
	for ( uint8_t i = 0; i < 2u; i++ )
	{
		const uint8_t *p = s_port->page( i );
		for ( unsigned k = 0; k < SET_RECORD_BYTES; k++ )
			if ( p[k] != 0xFFu )
				blank = false;
		pps_user_t v;
		uint32_t seq;
		if ( !decode( p, &v, &seq ) )
			continue;
		// Newer: (int32_t)( a - b ) > 0, so the sequence may wrap.
		if ( s_newest < 0 || (int32_t)( seq - s_seq ) > 0 )
		{
			s_newest = i;
			s_seq = seq;
			best = v;
		}
	}
	if ( s_newest < 0 )
		return blank ? SET_LOAD_BLANK : SET_LOAD_BAD;
	// A record of another build: into the bounds of this build (D35).
	best.minMv = clamp16( best.minMv, LIM_V_LO, LIM_V_HI );
	best.maxMv = clamp16( best.maxMv, best.minMv, LIM_V_HI );
	best.maxMa = clamp16( best.maxMa, LIM_I_LO, LIM_I_HI );
	*u = best;
	s_saved = best;
	s_haveSaved = true;
	return SET_LOAD_OK;
}

void settings_save( const pps_user_t *u )
{
	if ( s_haveSaved && same( u, &s_saved ) )
	{
		// The newest record holds these values: nothing to write.
		if ( s_state == SET_PENDING )
			s_state = SET_SAVED;
		return;
	}
	s_want = *u;
	s_state = SET_PENDING;
}

void settings_step( uint32_t now )
{
	if ( s_state != SET_PENDING || !s_port || !pe_flash_ok( ctl_pe(), now ) )
		return;
	uint8_t page = (uint8_t)( s_newest == 0 ? 1 : 0 ); // not the newest record
	if ( s_erased != page )
	{
		s_port->erase( page ); // this pass: the erase only
		s_erased = page;
		return;
	}
	// Next pass: program the record, then read it back.
	uint32_t words[FLASH_PORT_PAGE_WORDS];
	for ( unsigned i = 0; i < FLASH_PORT_PAGE_WORDS; i++ )
		words[i] = 0xFFFFFFFFu;
	uint8_t rec[SET_RECORD_BYTES];
	encode( rec, &s_want, s_seq + 1u );
	for ( unsigned i = 0; i < SET_RECORD_BYTES / 4u; i++ )
		words[i] = get32( rec + 4u * i );
	s_port->program( page, words );
	s_erased = -1;
	if ( memcmp( s_port->page( page ), rec, SET_RECORD_BYTES ) != 0 )
	{
		s_state = SET_FAILED; // the RAM values stay; the next save tries again
		return;
	}
	s_newest = page;
	s_seq++;
	s_saved = s_want;
	s_haveSaved = true;
	s_state = SET_SAVED;
}

int settings_state( void )
{
	return s_state;
}

const char *settings_state_name( void )
{
	return s_state == SET_PENDING ? "pending" : s_state == SET_FAILED ? "failed" : "saved";
}
