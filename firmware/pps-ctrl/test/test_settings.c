// Host tests for src/app/settings with the fake flash: load (blank,
// valid, newer seq, bad records, clamp), save (only on change, erase and
// program in 2 passes, only when pe_flash_ok()), torn write, read-back.
// Build and run: "make test" in firmware/pps-ctrl/.

#include <string.h>

#include "app/console.h"
#include "app/ctl.h"
#include "app/settings.h"
#include "fakes/fake_flash.h"
#include "lib/crc32.h"
#include "lib/out.h"
#include "sink_fixture.h"
#include "test.h"

// Write a record into a fake page (as the firmware would).
static void put_record( uint8_t page, uint32_t magic, uint8_t version, bool on, uint32_t seq, uint16_t minMv,
	uint16_t maxMv, uint16_t maxMa )
{
	uint8_t *p = fake_page[page];
	memset( p, 0xFF, FLASH_PORT_PAGE_BYTES );
	uint8_t r[SET_RECORD_BYTES] = { 0 };
	for ( int i = 0; i < 4; i++ )
	{
		r[i] = (uint8_t)( magic >> ( 8 * i ) );
		r[8 + i] = (uint8_t)( seq >> ( 8 * i ) );
	}
	r[4] = version;
	r[5] = on ? 1 : 0;
	r[12] = (uint8_t)minMv;
	r[13] = (uint8_t)( minMv >> 8 );
	r[14] = (uint8_t)maxMv;
	r[15] = (uint8_t)( maxMv >> 8 );
	r[16] = (uint8_t)maxMa;
	r[17] = (uint8_t)( maxMa >> 8 );
	uint32_t c = crc32( r, 20 );
	for ( int i = 0; i < 4; i++ )
		r[20 + i] = (uint8_t)( c >> ( 8 * i ) );
	memcpy( p, r, sizeof( r ) );
}

static uint32_t seq_of( uint8_t page )
{
	const uint8_t *p = fake_page[page];
	return (uint32_t)p[8] | ( (uint32_t)p[9] << 8 ) | ( (uint32_t)p[10] << 16 ) | ( (uint32_t)p[11] << 24 );
}

static bool is_default( const pps_user_t *u )
{
	return !u->on && u->minMv == LIM_V_LO && u->maxMv == LIM_V_HI && u->maxMa == LIM_I_HI;
}

static void test_load( void )
{
	pps_user_t u;
	// Blank: off with the defaults.
	fake_flash_reset();
	settings_init( &fake_flash_port );
	CHECK( settings_load( &u ) == SET_LOAD_BLANK && is_default( &u ) );
	// No port: the same.
	settings_init( 0 );
	CHECK( settings_load( &u ) == SET_LOAD_BLANK && is_default( &u ) );

	// One valid page (A or B).
	fake_flash_reset();
	put_record( 1, SET_MAGIC, 1, true, 7, 4000, 12000, 2000 );
	settings_init( &fake_flash_port );
	CHECK( settings_load( &u ) == SET_LOAD_OK );
	CHECK( u.on && u.minMv == 4000 && u.maxMv == 12000 && u.maxMa == 2000 );

	// Both valid: the newer seq wins, also across the wrap.
	put_record( 0, SET_MAGIC, 1, true, 8, 5000, 9000, 1500 );
	CHECK( settings_load( &u ) == SET_LOAD_OK && u.minMv == 5000 );
	put_record( 0, SET_MAGIC, 1, false, 0xFFFFFFFFu, 5000, 9000, 1500 );
	put_record( 1, SET_MAGIC, 1, true, 0, 4000, 12000, 2000 ); // 0 is newer than 0xFFFFFFFF
	CHECK( settings_load( &u ) == SET_LOAD_OK && u.on && u.minMv == 4000 );

	// Bad CRC, bad magic, version 2: the other page is used.
	put_record( 0, SET_MAGIC, 1, true, 20, 6000, 9000, 1500 );
	fake_page[0][13] ^= 0x01u; // CRC no longer fits
	CHECK( settings_load( &u ) == SET_LOAD_OK && u.minMv == 4000 );
	put_record( 0, 0x12345678u, 1, true, 20, 6000, 9000, 1500 );
	CHECK( settings_load( &u ) == SET_LOAD_OK && u.minMv == 4000 );
	put_record( 0, SET_MAGIC, 2, true, 20, 6000, 9000, 1500 );
	CHECK( settings_load( &u ) == SET_LOAD_OK && u.minMv == 4000 );
	// min > max is not valid.
	put_record( 0, SET_MAGIC, 1, true, 20, 9000, 6000, 1500 );
	CHECK( settings_load( &u ) == SET_LOAD_OK && u.minMv == 4000 );
	// No valid page, not blank: off with the defaults.
	put_record( 1, SET_MAGIC, 2, true, 3, 4000, 12000, 2000 );
	CHECK( settings_load( &u ) == SET_LOAD_BAD && is_default( &u ) );

	// Out-of-bound values clamp into this build (D35).
	fake_flash_reset();
	put_record( 0, SET_MAGIC, 1, true, 1, 3300, 25000, 6000 );
	CHECK( settings_load( &u ) == SET_LOAD_OK );
	CHECK( u.minMv == LIM_V_LO && u.maxMv == LIM_V_HI && u.maxMa == LIM_I_HI );
	put_record( 0, SET_MAGIC, 1, true, 1, 3300, 3500, 500 ); // floor 0 record
	CHECK( settings_load( &u ) == SET_LOAD_OK );
	CHECK( u.minMv == LIM_V_LO && u.maxMv == ( LIM_V_LO > 3500u ? LIM_V_LO : 3500u ) && u.maxMa == LIM_I_LO );
}

// Ready at fixed 5 V, flash allowed (pe_flash_ok() after 100 ms).
static void ready( void )
{
	bring_up();
	stub_now += 200;
	step();
	CHECK( pe_flash_ok( &s_pe, stub_now ) );
}

static void test_save( void )
{
	pps_user_t u, v;
	fake_flash_reset();
	settings_init( &fake_flash_port );
	CHECK( settings_load( &u ) == SET_LOAD_BLANK );
	ready();

	// A change: one erase, then (next pass) one program; page A first.
	u = ( pps_user_t ){ true, 4000, 12000, 2000 };
	ctl_set_limits( &u );
	CHECK( settings_state() == SET_PENDING && strcmp( settings_state_name(), "pending" ) == 0 );
	CHECK( ctl_user_limits()->on && ctl_user_limits()->maxMa == 2000 );
	settings_step( stub_now );
	CHECK( fake_erases == 1 && fake_programs == 0 && settings_state() == SET_PENDING );
	settings_step( stub_now );
	CHECK( fake_erases == 1 && fake_programs == 1 && settings_state() == SET_SAVED );
	CHECK( strcmp( settings_state_name(), "saved" ) == 0 );
	settings_init( &fake_flash_port );
	CHECK( settings_load( &v ) == SET_LOAD_OK && v.on && v.minMv == 4000 && v.maxMv == 12000 );

	// The same values: no erase.
	settings_save( &u );
	settings_step( stub_now );
	settings_step( stub_now );
	CHECK( fake_erases == 1 && settings_state() == SET_SAVED );

	// The next change goes to page B with seq + 1; the newest wins.
	u.maxMv = 9000;
	settings_save( &u );
	settings_step( stub_now );
	settings_step( stub_now );
	CHECK( fake_erases == 2 && fake_programs == 2 && seq_of( 1 ) == seq_of( 0 ) + 1u );
	settings_init( &fake_flash_port );
	CHECK( settings_load( &v ) == SET_LOAD_OK && v.maxMv == 9000 );
	// And back to page A.
	u.on = false;
	settings_save( &u );
	settings_step( stub_now );
	settings_step( stub_now );
	CHECK( fake_erases == 3 && seq_of( 0 ) == seq_of( 1 ) + 1u );
	settings_init( &fake_flash_port );
	CHECK( settings_load( &v ) == SET_LOAD_OK && !v.on && v.maxMv == 9000 );

	// No write while pe_flash_ok() is false (Request pending).
	u.on = true;
	settings_save( &u );
	console_exec( "set 9 1.5" );
	CHECK( !pe_flash_ok( &s_pe, stub_now ) );
	settings_step( stub_now );
	CHECK( fake_erases == 3 && settings_state() == SET_PENDING );
	step(); // the Request: WAIT_ACCEPT
	settings_step( stub_now );
	CHECK( fake_erases == 3 );
	accept_and_ready();
	settings_step( stub_now ); // within 100 ms of the PS_RDY
	CHECK( fake_erases == 3 );
	stub_now += 100;
	settings_step( stub_now );
	CHECK( fake_erases == 4 && fake_programs == 3 );
	// The erase pass and the program pass are separate; a busy policy in
	// between delays the program.
	console_exec( "5v" );
	settings_step( stub_now );
	CHECK( fake_programs == 3 && settings_state() == SET_PENDING );
	step();
	accept_and_ready();
	stub_now += 100;
	settings_step( stub_now );
	CHECK( fake_programs == 4 && settings_state() == SET_SAVED );
	(void)take_text();

	// Torn write (power loss after the erase): the old record stays.
	settings_init( &fake_flash_port );
	CHECK( settings_load( &v ) == SET_LOAD_OK && v.on );
	ready();
	settings_init( &fake_flash_port );
	settings_load( &v );
	u = v;
	u.maxMa = 1500;
	settings_save( &u );
	fake_tear = true;
	settings_step( stub_now );
	settings_step( stub_now );
	settings_init( &fake_flash_port );
	CHECK( settings_load( &v ) == SET_LOAD_OK && v.on && v.maxMa != 1500 );

	// Read-back difference: failed, the RAM values stay, the next save
	// tries again.
	ready();
	settings_init( &fake_flash_port );
	settings_load( &v );
	u = v;
	u.maxMa = 1500;
	ctl_set_limits( &u );
	fake_flip = 3;
	settings_step( stub_now );
	settings_step( stub_now );
	CHECK( settings_state() == SET_FAILED && strcmp( settings_state_name(), "failed" ) == 0 );
	CHECK( ctl_user_limits()->maxMa == 1500 );
	ctl_set_limits( &u );
	CHECK( settings_state() == SET_PENDING );
	settings_step( stub_now );
	settings_step( stub_now );
	CHECK( settings_state() == SET_SAVED );
	settings_init( &fake_flash_port );
	CHECK( settings_load( &v ) == SET_LOAD_OK && v.maxMa == 1500 );

	// A change back to the saved values cancels a pending save.
	u.maxMa = 1000;
	settings_save( &u );
	CHECK( settings_state() == SET_PENDING );
	u.maxMa = 1500;
	settings_save( &u );
	CHECK( settings_state() == SET_SAVED );
	int e = fake_erases;
	settings_step( stub_now );
	CHECK( fake_erases == e );
	(void)take_text();
}

int main( void )
{
	test_load();
	test_save();
	return test_summary();
}
