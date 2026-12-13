// Host tests for src/app/settings with the fake flash: load (blank,
// valid, newer seq, bad records, clamp), save (only on change, erase and
// program in 2 passes, only when pe_flash_ok()), torn write, read-back,
// record v2 with the presets and the readback switch, v1 migration (D50).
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
	uint8_t r[SET_RECORD_V1_BYTES] = { 0 };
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

// Write a v2 record (D50) into a fake page.
static void put_v2( uint8_t page, uint32_t seq, uint8_t flags, uint16_t minMv, uint16_t maxMv, uint16_t maxMa,
	const preset_t *pre )
{
	uint8_t *p = fake_page[page];
	memset( p, 0xFF, FLASH_PORT_PAGE_BYTES );
	uint8_t r[SET_RECORD_BYTES] = { 0 };
	uint16_t v[3 + 2 * PRESET_N];
	v[0] = minMv;
	v[1] = maxMv;
	v[2] = maxMa;
	for ( int k = 0; k < PRESET_N; k++ )
	{
		v[3 + 2 * k] = pre[k].mv;
		v[4 + 2 * k] = pre[k].ma;
	}
	for ( int i = 0; i < 4; i++ )
	{
		r[i] = (uint8_t)( SET_MAGIC >> ( 8 * i ) );
		r[8 + i] = (uint8_t)( seq >> ( 8 * i ) );
	}
	r[4] = 2;
	r[5] = flags;
	for ( int i = 0; i < 3; i++ )
	{
		r[12 + 2 * i] = (uint8_t)v[i];
		r[13 + 2 * i] = (uint8_t)( v[i] >> 8 );
	}
	for ( int i = 0; i < 2 * PRESET_N; i++ )
	{
		r[20 + 2 * i] = (uint8_t)v[3 + i];
		r[21 + 2 * i] = (uint8_t)( v[3 + i] >> 8 );
	}
	uint32_t c = crc32( r, 60 );
	for ( int i = 0; i < 4; i++ )
		r[60 + i] = (uint8_t)( c >> ( 8 * i ) );
	memcpy( p, r, sizeof( r ) );
}

static const preset_t PRE_DEF[PRESET_N] = { { 3300, 1000 }, { 4200, 1000 }, { 5000, 1000 }, { 12000, 1000 } };

static bool presets_are( const settings_t *st, const preset_t *pre )
{
	for ( int k = 0; k < PRESET_N; k++ )
		if ( st->pre[k].mv != pre[k].mv || st->pre[k].ma != pre[k].ma )
			return false;
	return true;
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
	settings_t st;
	pps_user_t u;
	int ld;
	// Blank: off with the defaults.
	fake_flash_reset();
	settings_init( &fake_flash_port );
	CHECK( ( ld = settings_load( &st ), u = st.lim, ld ) == SET_LOAD_BLANK && is_default( &u ) );
	// No port: the same.
	settings_init( 0 );
	CHECK( ( ld = settings_load( &st ), u = st.lim, ld ) == SET_LOAD_BLANK && is_default( &u ) );

	// One valid page (A or B).
	fake_flash_reset();
	put_record( 1, SET_MAGIC, 1, true, 7, 4000, 12000, 2000 );
	settings_init( &fake_flash_port );
	CHECK( ( ld = settings_load( &st ), u = st.lim, ld ) == SET_LOAD_V1 );
	CHECK( u.on && u.minMv == 4000 && u.maxMv == 12000 && u.maxMa == 2000 );

	// Both valid: the newer seq wins, also across the wrap.
	put_record( 0, SET_MAGIC, 1, true, 8, 5000, 9000, 1500 );
	CHECK( ( ld = settings_load( &st ), u = st.lim, ld ) == SET_LOAD_V1 && u.minMv == 5000 );
	put_record( 0, SET_MAGIC, 1, false, 0xFFFFFFFFu, 5000, 9000, 1500 );
	put_record( 1, SET_MAGIC, 1, true, 0, 4000, 12000, 2000 ); // 0 is newer than 0xFFFFFFFF
	CHECK( ( ld = settings_load( &st ), u = st.lim, ld ) == SET_LOAD_V1 && u.on && u.minMv == 4000 );

	// Bad CRC, bad magic, version 2: the other page is used.
	put_record( 0, SET_MAGIC, 1, true, 20, 6000, 9000, 1500 );
	fake_page[0][13] ^= 0x01u; // CRC no longer fits
	CHECK( ( ld = settings_load( &st ), u = st.lim, ld ) == SET_LOAD_V1 && u.minMv == 4000 );
	put_record( 0, 0x12345678u, 1, true, 20, 6000, 9000, 1500 );
	CHECK( ( ld = settings_load( &st ), u = st.lim, ld ) == SET_LOAD_V1 && u.minMv == 4000 );
	put_record( 0, SET_MAGIC, 3, true, 20, 6000, 9000, 1500 );
	CHECK( ( ld = settings_load( &st ), u = st.lim, ld ) == SET_LOAD_V1 && u.minMv == 4000 );
	// min > max is not valid.
	put_record( 0, SET_MAGIC, 1, true, 20, 9000, 6000, 1500 );
	CHECK( ( ld = settings_load( &st ), u = st.lim, ld ) == SET_LOAD_V1 && u.minMv == 4000 );
	// No valid page, not blank: off with the defaults.
	put_record( 1, SET_MAGIC, 3, true, 3, 4000, 12000, 2000 );
	CHECK( ( ld = settings_load( &st ), u = st.lim, ld ) == SET_LOAD_BAD && is_default( &u ) );

	// Out-of-bound values clamp into this build (D35).
	fake_flash_reset();
	put_record( 0, SET_MAGIC, 1, true, 1, 3300, 25000, 6000 );
	CHECK( ( ld = settings_load( &st ), u = st.lim, ld ) == SET_LOAD_V1 );
	CHECK( u.minMv == LIM_V_LO && u.maxMv == LIM_V_HI && u.maxMa == LIM_I_HI );
	put_record( 0, SET_MAGIC, 1, true, 1, 3300, 3500, 500 ); // floor 0 record
	CHECK( ( ld = settings_load( &st ), u = st.lim, ld ) == SET_LOAD_V1 );
	CHECK( u.minMv == LIM_V_LO && u.maxMv == ( LIM_V_LO > 3500u ? LIM_V_LO : 3500u ) && u.maxMa == LIM_I_LO );
}

// The limits part of the record: load, and save through the snapshot.
static int load_lim( pps_user_t *v )
{
	settings_t st;
	int r = settings_load( &st );
	*v = st.lim;
	return r;
}
static void save_lim( const pps_user_t *u )
{
	settings_t st = *settings_now();
	st.lim = *u;
	settings_save( &st );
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
	CHECK( load_lim( &u ) == SET_LOAD_BLANK );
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
	CHECK( load_lim( &v ) == SET_LOAD_OK && v.on && v.minMv == 4000 && v.maxMv == 12000 );

	// The same values: no erase.
	save_lim( &u );
	settings_step( stub_now );
	settings_step( stub_now );
	CHECK( fake_erases == 1 && settings_state() == SET_SAVED );

	// The next change goes to page B with seq + 1; the newest wins.
	u.maxMv = 9000;
	save_lim( &u );
	settings_step( stub_now );
	settings_step( stub_now );
	CHECK( fake_erases == 2 && fake_programs == 2 && seq_of( 1 ) == seq_of( 0 ) + 1u );
	settings_init( &fake_flash_port );
	CHECK( load_lim( &v ) == SET_LOAD_OK && v.maxMv == 9000 );
	// And back to page A.
	u.on = false;
	save_lim( &u );
	settings_step( stub_now );
	settings_step( stub_now );
	CHECK( fake_erases == 3 && seq_of( 0 ) == seq_of( 1 ) + 1u );
	settings_init( &fake_flash_port );
	CHECK( load_lim( &v ) == SET_LOAD_OK && !v.on && v.maxMv == 9000 );

	// No write while pe_flash_ok() is false (Request pending).
	u.on = true;
	save_lim( &u );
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
	CHECK( load_lim( &v ) == SET_LOAD_OK && v.on );
	ready();
	settings_init( &fake_flash_port );
	load_lim( &v );
	u = v;
	u.maxMa = 1500;
	save_lim( &u );
	fake_tear = true;
	settings_step( stub_now );
	settings_step( stub_now );
	settings_init( &fake_flash_port );
	CHECK( load_lim( &v ) == SET_LOAD_OK && v.on && v.maxMa != 1500 );

	// Read-back difference: failed, the RAM values stay, the next save
	// tries again.
	ready();
	settings_init( &fake_flash_port );
	load_lim( &v );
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
	CHECK( load_lim( &v ) == SET_LOAD_OK && v.maxMa == 1500 );

	// A change back to the saved values cancels a pending save.
	u.maxMa = 1000;
	save_lim( &u );
	CHECK( settings_state() == SET_PENDING );
	u.maxMa = 1500;
	save_lim( &u );
	CHECK( settings_state() == SET_SAVED );
	int e = fake_erases;
	settings_step( stub_now );
	CHECK( fake_erases == e );
	(void)take_text();
}

// Record v2 (D50): presets, readback switch, v1 migration.
static void test_v2( void )
{
	settings_t st;
	const preset_t pre[PRESET_N] = { { 3300, 1000 }, { 9000, 1500 }, { 0, 0 }, { 21000, 5000 }, { 20, 1000 } };

	// Blank and not valid: limits off, the preset defaults, readback off.
	fake_flash_reset();
	settings_init( &fake_flash_port );
	CHECK( settings_load( &st ) == SET_LOAD_BLANK && presets_are( &st, PRE_DEF ) && !st.rbShow );
	CHECK( presets_are( settings_now(), PRE_DEF ) );
	put_record( 0, 0x12345678u, 1, true, 1, 4000, 9000, 2000 );
	CHECK( settings_load( &st ) == SET_LOAD_BAD && presets_are( &st, PRE_DEF ) && !st.rbShow );
	settings_init( 0 );
	CHECK( presets_are( settings_now(), PRE_DEF ) && !settings_now()->rbShow );

	// A valid v2 record.
	fake_flash_reset();
	put_v2( 1, 5, 3, 4000, 12000, 2000, pre );
	settings_init( &fake_flash_port );
	CHECK( settings_load( &st ) == SET_LOAD_OK && presets_are( &st, pre ) && st.rbShow );
	CHECK( st.lim.on && st.lim.minMv == 4000 && st.lim.maxMv == 12000 && st.lim.maxMa == 2000 );
	CHECK( presets_are( settings_now(), pre ) && settings_now()->rbShow );
	put_v2( 1, 5, 2, 4000, 12000, 2000, pre );
	CHECK( settings_load( &st ) == SET_LOAD_OK && !st.lim.on && st.rbShow );

	// Bad CRC of v2: the other page (blank) -> not valid.
	put_v2( 1, 5, 3, 4000, 12000, 2000, pre );
	fake_page[1][30] ^= 0x10u;
	CHECK( settings_load( &st ) == SET_LOAD_BAD && presets_are( &st, PRE_DEF ) );
	// v2 with min > max: not valid.
	put_v2( 1, 5, 3, 9000, 4000, 2000, pre );
	CHECK( settings_load( &st ) == SET_LOAD_BAD );

	// A bad preset loads as empty; the record stays valid.
	preset_t badp[PRESET_N] = { { 3310, 1000 }, { 9000, 950 }, { 21020, 1000 }, { 9000, 5050 }, { 0, 1000 },
		{ 5000, 1020 }, { 5000, 1000 } };
	put_v2( 1, 5, 0, 4000, 12000, 2000, badp );
	CHECK( settings_load( &st ) == SET_LOAD_OK );
	for ( int k = 0; k < 6; k++ )
		CHECK( st.pre[k].mv == 0 && st.pre[k].ma == 0 );
	CHECK( st.pre[6].mv == 5000 && st.pre[6].ma == 1000 );

	// v1 and v2 pages: the newer seq wins, both orders.
	put_v2( 0, 7, 1, 5000, 9000, 1500, pre );
	put_record( 1, SET_MAGIC, 1, true, 8, 4000, 12000, 2000 );
	CHECK( settings_load( &st ) == SET_LOAD_V1 && st.lim.minMv == 4000 && presets_are( &st, PRE_DEF ) );
	CHECK( !st.rbShow );
	put_record( 1, SET_MAGIC, 1, true, 6, 4000, 12000, 2000 );
	CHECK( settings_load( &st ) == SET_LOAD_OK && st.lim.minMv == 5000 && presets_are( &st, pre ) );
	put_v2( 1, 9, 1, 6000, 9000, 1500, pre );
	put_record( 0, SET_MAGIC, 1, true, 10, 4000, 12000, 2000 );
	CHECK( settings_load( &st ) == SET_LOAD_V1 && st.lim.minMv == 4000 );
	put_record( 0, SET_MAGIC, 1, true, 8, 4000, 12000, 2000 );
	CHECK( settings_load( &st ) == SET_LOAD_OK && st.lim.minMv == 6000 );
}

// Migration and snapshot saves.
static void test_v2_save( void )
{
	settings_t st;

	// A v1 record: no write at boot; the first change writes v2 to the
	// other page with seq + 1.
	fake_flash_reset();
	put_record( 0, SET_MAGIC, 1, true, 41, 4000, 12000, 2000 );
	settings_init( &fake_flash_port );
	CHECK( settings_load( &st ) == SET_LOAD_V1 );
	ready();
	for ( int i = 0; i < 5; i++ )
		settings_step( stub_now );
	CHECK( fake_erases == 0 && fake_programs == 0 && settings_state() == SET_SAVED );
	st = *settings_now();
	st.pre[4] = ( preset_t ){ 9000, 1500 };
	settings_save( &st );
	CHECK( settings_state() == SET_PENDING );
	settings_step( stub_now );
	settings_step( stub_now );
	CHECK( fake_erases == 1 && fake_programs == 1 && settings_state() == SET_SAVED );
	CHECK( seq_of( 1 ) == 42u && fake_page[1][4] == 2 );
	settings_init( &fake_flash_port );
	CHECK( settings_load( &st ) == SET_LOAD_OK && st.lim.on && st.lim.minMv == 4000 );
	CHECK( st.pre[4].mv == 9000 && st.pre[4].ma == 1500 && st.pre[0].mv == 3300 );
	// The rest of the page stays erased.
	bool ff = true;
	for ( unsigned i = SET_RECORD_BYTES; i < FLASH_PORT_PAGE_BYTES; i++ )
		if ( fake_page[1][i] != 0xFFu )
			ff = false;
	CHECK( ff );

	// Snapshot: a preset save during a pending limits save keeps both.
	ready();
	settings_init( &fake_flash_port );
	settings_load( &st );
	pps_user_t u = st.lim;
	u.maxMa = 3000;
	ctl_set_limits( &u );
	CHECK( settings_state() == SET_PENDING );
	st = *settings_now();
	CHECK( st.lim.maxMa == 3000 );
	st.pre[9] = ( preset_t ){ 7000, 2000 };
	settings_save( &st );
	settings_step( stub_now );
	settings_step( stub_now );
	CHECK( settings_state() == SET_SAVED );
	settings_init( &fake_flash_port );
	CHECK( settings_load( &st ) == SET_LOAD_OK && st.lim.maxMa == 3000 && st.pre[9].mv == 7000 && st.pre[9].ma == 2000 );

	// The readback switch is saved; the same values write nothing.
	st = *settings_now();
	st.rbShow = true;
	settings_save( &st );
	settings_step( stub_now );
	settings_step( stub_now );
	int e = fake_erases;
	settings_save( &st );
	settings_step( stub_now );
	CHECK( fake_erases == e && settings_state() == SET_SAVED );
	settings_init( &fake_flash_port );
	CHECK( settings_load( &st ) == SET_LOAD_OK && st.rbShow );

	// Torn v2 write: the old record stays.
	st.pre[0] = ( preset_t ){ 0, 0 };
	settings_save( &st );
	fake_tear = true;
	settings_step( stub_now );
	settings_step( stub_now );
	settings_init( &fake_flash_port );
	CHECK( settings_load( &st ) == SET_LOAD_OK && st.pre[0].mv == 3300 && st.rbShow );
	(void)take_text();
}

int main( void )
{
	test_load();
	test_save();
	test_v2();
	test_v2_save();
	return test_summary();
}
