// Settings record in flash. See settings.h.

#include <stdbool.h>
#include <string.h>

#include "app/ctl.h"
#include "app/settings.h"
#include "lib/crc32.h"

static const flash_port_t *s_port;
static int s_newest = -1;  // page of the newest valid record, -1: none
static uint32_t s_seq;     // its sequence number
static settings_t s_saved; // its values
static bool s_haveSaved;
static settings_t s_now;   // the snapshot (values to save)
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

// Build the 64 record bytes (v2, D50).
static void encode( uint8_t rec[SET_RECORD_BYTES], const settings_t *v, uint32_t seq )
{
	memset( rec, 0, SET_RECORD_BYTES );
	put32( rec, SET_MAGIC );
	rec[4] = SET_VERSION;
	rec[5] = (uint8_t)( ( v->lim.on ? 1u : 0u ) | ( v->rbShow ? 2u : 0u ) );
	put32( rec + 8, seq );
	put16( rec + 12, v->lim.minMv );
	put16( rec + 14, v->lim.maxMv );
	put16( rec + 16, v->lim.maxMa );
	for ( unsigned k = 0; k < PRESET_N; k++ )
	{
		put16( rec + 20 + 4 * k, v->pre[k].mv );
		put16( rec + 22 + 4 * k, v->pre[k].ma );
	}
	put32( rec + 60, crc32( rec, 60 ) );
}

// Preset defaults (D51): 3.30 V, 4.20 V, 5.00 V, 12.00 V at 1.00 A; the
// other slots empty.
static void defaults( settings_t *v )
{
	memset( v, 0, sizeof( *v ) );
	v->lim.on = false;
	v->lim.minMv = LIM_V_LO;
	v->lim.maxMv = LIM_V_HI;
	v->lim.maxMa = LIM_I_HI;
	static const uint16_t mv[4] = { 3300, 4200, 5000, 12000 };
	for ( unsigned k = 0; k < 4u; k++ )
	{
		v->pre[k].mv = mv[k];
		v->pre[k].ma = 1000;
	}
}

// A preset that is not empty and not inside 1-21000 mV (20 mV step) and
// 1000-5000 mA (50 mA step) loads as empty (D50).
static preset_t preset_ok( uint16_t mv, uint16_t ma )
{
	preset_t p = { 0, 0 };
	if ( mv >= 1u && mv <= 21000u && mv % PPS_STEP_MV == 0 && ma >= 1000u && ma <= 5000u && ma % PPS_STEP_MA == 0 )
	{
		p.mv = mv;
		p.ma = ma;
	}
	return p;
}

// Valid record: magic, version 2 (or 1), CRC, minMv <= maxMv. v gets the
// values (v1: the defaults for the rest); *ver the version.
static bool decode( const uint8_t *rec, settings_t *v, uint32_t *seq, uint8_t *ver )
{
	if ( get32( rec ) != SET_MAGIC )
		return false;
	*ver = rec[4];
	if ( *ver == SET_VERSION )
	{
		if ( get32( rec + 60 ) != crc32( rec, 60 ) )
			return false;
	}
	else if ( *ver != SET_VERSION_V1 || get32( rec + 20 ) != crc32( rec, 20 ) )
		return false;
	defaults( v );
	v->lim.on = ( rec[5] & 1u ) != 0;
	*seq = get32( rec + 8 );
	v->lim.minMv = get16( rec + 12 );
	v->lim.maxMv = get16( rec + 14 );
	v->lim.maxMa = get16( rec + 16 );
	if ( *ver == SET_VERSION )
	{
		v->rbShow = ( rec[5] & 2u ) != 0;
		for ( unsigned k = 0; k < PRESET_N; k++ )
			v->pre[k] = preset_ok( get16( rec + 20 + 4 * k ), get16( rec + 22 + 4 * k ) );
	}
	return v->lim.minMv <= v->lim.maxMv;
}

static uint16_t clamp16( uint16_t v, uint16_t lo, uint16_t hi )
{
	return v < lo ? lo : v > hi ? hi : v;
}

static bool same( const settings_t *a, const settings_t *b )
{
	if ( a->lim.on != b->lim.on || a->lim.minMv != b->lim.minMv || a->lim.maxMv != b->lim.maxMv ||
		a->lim.maxMa != b->lim.maxMa || a->rbShow != b->rbShow )
		return false;
	for ( unsigned k = 0; k < PRESET_N; k++ )
		if ( a->pre[k].mv != b->pre[k].mv || a->pre[k].ma != b->pre[k].ma )
			return false;
	return true;
}

void settings_init( const flash_port_t *port )
{
	s_port = port;
	s_newest = -1;
	s_seq = 0;
	s_haveSaved = false;
	s_state = SET_SAVED;
	s_erased = -1;
	defaults( &s_now );
}

int settings_load( settings_t *u )
{
	defaults( u );
	s_now = *u;
	s_newest = -1;
	s_haveSaved = false;
	if ( !s_port )
		return SET_LOAD_BLANK;
	bool blank = true;
	settings_t best = *u;
	uint8_t bestVer = 0;
	for ( uint8_t i = 0; i < 2u; i++ )
	{
		const uint8_t *p = s_port->page( i );
		for ( unsigned k = 0; k < SET_RECORD_BYTES; k++ )
			if ( p[k] != 0xFFu )
				blank = false;
		settings_t v;
		uint32_t seq;
		uint8_t ver;
		if ( !decode( p, &v, &seq, &ver ) )
			continue;
		// Newer: (int32_t)( a - b ) > 0, so the sequence may wrap.
		if ( s_newest < 0 || (int32_t)( seq - s_seq ) > 0 )
		{
			s_newest = i;
			s_seq = seq;
			best = v;
			bestVer = ver;
		}
	}
	if ( s_newest < 0 )
		return blank ? SET_LOAD_BLANK : SET_LOAD_BAD;
	// A record of another build: into the bounds of this build (D35).
	best.lim.minMv = clamp16( best.lim.minMv, LIM_V_LO, LIM_V_HI );
	best.lim.maxMv = clamp16( best.lim.maxMv, best.lim.minMv, LIM_V_HI );
	best.lim.maxMa = clamp16( best.lim.maxMa, LIM_I_LO, LIM_I_HI );
	*u = best;
	s_now = best;
	s_saved = best;
	s_haveSaved = true;
	return bestVer == SET_VERSION ? SET_LOAD_OK : SET_LOAD_V1;
}

void settings_save( const settings_t *u )
{
	s_now = *u;
	if ( s_haveSaved && same( u, &s_saved ) )
	{
		// The newest record holds these values: nothing to write.
		if ( s_state == SET_PENDING )
			s_state = SET_SAVED;
		return;
	}
	s_state = SET_PENDING;
}

const settings_t *settings_now( void )
{
	return &s_now;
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
	settings_t w = s_now;
	encode( rec, &w, s_seq + 1u );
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
	s_saved = w;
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
