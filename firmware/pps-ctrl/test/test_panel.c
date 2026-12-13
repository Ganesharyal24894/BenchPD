// Host tests for src/app/panel and src/app/view with the PHY stub: view
// text, home, menu, Set V/I (steps, clamp, D3 current cut, 1 s commit,
// BUSY retry), Scan charger. The tests compare the framebuffer with lines
// drawn by gfx_text() here.
// Build and run: "make test" in firmware/pps-ctrl/ (built with
// -DPANEL_TEST_ITEM: one more menu item, "Test item").

#include <string.h>

#include "app/console.h"
#include "app/ctl.h"
#include "app/panel.h"
#include "app/view.h"
#include "lib/gfx.h"
#include "lib/out.h"
#include "pd/pd_msg.h"
#include "sink_fixture.h"
#include "test.h"

// Lowest set point voltage of the owner charger with this build's floor.
#define MIN_MV ( PPS_V_FLOOR_MV > 3300u ? PPS_V_FLOOR_MV : 3300u )

static int s_testOpened;

// The extra menu item of the test build.
void panel_test_open( uint32_t now )
{
	(void)now;
	s_testOpened++;
}

static gfx_t s_want;

// True if the page (scale 2: two pages) shows text, drawn as the panel
// draws a line.
static bool line_eq( uint8_t page, const char *text, uint8_t scale, bool inv )
{
	gfx_init( &s_want );
	uint8_t y = (uint8_t)( page * 8u );
	gfx_text( &s_want, 0, y, text, scale );
	if ( inv )
		gfx_invert( &s_want, 0, y, GFX_W, (uint8_t)( 8u * scale ) );
	const gfx_t *g = panel_gfx();
	for ( unsigned j = y; j < y + 8u * scale; j++ )
		for ( unsigned x = 0; x < GFX_W; x++ )
			if ( gfx_get( g, (uint8_t)x, (uint8_t)j ) != gfx_get( &s_want, (uint8_t)x, (uint8_t)j ) )
				return false;
	return true;
}

// As line_eq(), and print the page on a mismatch.
static bool line_is( uint8_t page, const char *text, uint8_t scale, bool inv )
{
	if ( line_eq( page, text, scale, inv ) )
		return true;
	printf( "  page %u is not \"%s\" (scale %u%s)\n", page, text, scale, inv ? ", inverted" : "" );
	return false;
}

// One main loop pass as in main.c: PD, then the panel.
static void pass( void )
{
	step();
	panel_step( stub_now );
}

// Passes for ms, one per ms.
static void run( uint32_t ms )
{
	for ( uint32_t i = 0; i < ms; i++ )
	{
		pass();
		stub_now++;
	}
}

static void key( uint8_t k, uint8_t kind )
{
	key_ev_t ev = { k, kind };
	panel_key( &ev, stub_now );
	panel_step( stub_now );
}

static void keys( uint8_t k, uint8_t kind, int n )
{
	for ( int i = 0; i < n; i++ )
		key( k, kind );
}

static void start_5v( void )
{
	bring_up();
	panel_init( stub_now );
	pass();
	(void)take_text();
}

static void open_setvi( void )
{
	for ( int i = 0; i < 8 && !line_eq( 7, "Set V/I", 1, true ) && !line_eq( 6, "Set V/I", 1, true ); i++ )
		key( KEY_FWD, KEV_SHORT );
	key( KEY_FWD, KEV_LONG );
}

static void test_view( void )
{
	char t[VIEW_MAX + 1];
	pe_t pe;
	pe_init( &pe );
	view_contract( &pe, PE_REQ_OK, t );
	CHECK( strcmp( t, "waiting" ) == 0 );

	bring_up();
	view_contract( &s_pe, PE_REQ_OK, t );
	CHECK( strcmp( t, "5V fixed" ) == 0 );
	view_contract( &s_pe, PE_REQ_REFUSED, t );
	CHECK( strcmp( t, "REFUSED" ) == 0 );
	view_contract( &s_pe, PE_REQ_NO_CAPS, t );
	CHECK( strcmp( t, "5V fixed" ) == 0 );

	console_exec( "set 9 1.5" );
	view_contract( &s_pe, PE_REQ_OK, t );
	CHECK( strcmp( t, "5V fixed" ) == 0 );
	step();
	accept_and_ready();
	view_contract( &s_pe, PE_REQ_OK, t );
	CHECK( strcmp( t, "PPS 9.00V OK" ) == 0 );
	console_exec( "set 5 1.5" );
	view_contract( &s_pe, PE_REQ_OK, t );
	CHECK( strcmp( t, "PPS 9.00V" ) == 0 ); // Request pending

	view_volts( 9000, t );
	CHECK( strcmp( t, "9.00V" ) == 0 );
	view_volts( 11000, t );
	CHECK( strcmp( t, "11.00V" ) == 0 );
	view_volts( 3300, t );
	CHECK( strcmp( t, "3.30V" ) == 0 );
	view_amps( 1500, t );
	CHECK( strcmp( t, "1.50A" ) == 0 );
	view_amps( 50, t );
	CHECK( strcmp( t, "0.05A" ) == 0 );

	pps_range_t r;
	pd_pps_range( BENCH_PDO, 5, &r );
	view_range( &r, t );
	if ( PPS_V_FLOOR_MV == 4000u )
		CHECK( strcmp( t, "4.0-11.0V 3.00A" ) == 0 );
	else if ( PPS_V_FLOOR_MV <= 3300u )
		CHECK( strcmp( t, "3.3-11.0V 3.00A" ) == 0 );
	pd_pps_range( BENCH_PDO, 3, &r );
	view_range( &r, t );
	CHECK( strcmp( t, "no PPS" ) == 0 );

	const char *want[5] = { "F 5.00V 3.00A", "F 9.00V 3.00A", "F 12.00V 2.50A", "P3.3-5.9V 3.00A",
		"P3.3-11.0V 2.75A" };
	for ( int i = 0; i < 5; i++ )
	{
		view_pdo( BENCH_PDO[i], t );
		CHECK( strcmp( t, want[i] ) == 0 );
	}
	// Variable 5-12 V 3 A, battery 5-12 V, other APDO (PD32 Tables 6.7-6.12).
	view_pdo( ( 2u << 30 ) | ( 240u << 20 ) | ( 100u << 10 ) | 300u, t );
	CHECK( strcmp( t, "V5.0-12.0V 3.00A" ) == 0 );
	view_pdo( ( 1u << 30 ) | ( 240u << 20 ) | ( 100u << 10 ) | 100u, t );
	CHECK( strcmp( t, "B5.0-12.0V" ) == 0 );
	view_pdo( 0xD0000000u, t );
	CHECK( strcmp( t, "APDO" ) == 0 );
	(void)take_text();
}

static void test_home_menu( void )
{
	start_5v();
	// Home: state, start value 5.00 V / 1.00 A (D2), range, menu.
	CHECK( line_is( 0, "5V fixed", 1, false ) );
	CHECK( line_is( 1, "5.00V", 2, false ) );
	CHECK( line_is( 3, "1.00A", 2, false ) );
	if ( PPS_V_FLOOR_MV <= 3300u )
		CHECK( line_is( 5, "3.3-11.0V 3.00A", 1, false ) );
	CHECK( line_is( 6, "Scan charger", 1, true ) );
	CHECK( line_is( 7, "Set V/I", 1, false ) );

	// No change: no chunk is drawn again.
	panel_gfx()->dirty = 0;
	run( 50 );
	CHECK( panel_gfx()->dirty == 0 );

	// Cursor: next, next (the test item: the window moves), wrap.
	key( KEY_FWD, KEV_SHORT );
	CHECK( line_is( 6, "Scan charger", 1, false ) && line_is( 7, "Set V/I", 1, true ) );
	key( KEY_FWD, KEV_SHORT );
	CHECK( line_is( 6, "Set V/I", 1, false ) && line_is( 7, "Test item", 1, true ) );
	key( KEY_FWD, KEV_SHORT );
	CHECK( line_is( 6, "Scan charger", 1, true ) && line_is( 7, "Set V/I", 1, false ) );
	key( KEY_BACK, KEV_SHORT );
	CHECK( line_is( 7, "Test item", 1, true ) );
	// Only the menu rows changed.
	CHECK( line_is( 0, "5V fixed", 1, false ) && line_is( 1, "5.00V", 2, false ) );
	// A repeat or a both-keys event does nothing in the menu.
	key( KEY_FWD, KEV_REPEAT );
	key( KEY_BOTH, KEV_SHORT );
	key( KEY_BOTH, KEV_LONG );
	CHECK( line_is( 7, "Test item", 1, true ) );
	// Long fwd opens the item.
	s_testOpened = 0;
	key( KEY_FWD, KEV_LONG );
	CHECK( s_testOpened == 1 );

	// A shell set point shows on home (no open edit).
	console_exec( "set 9 1.5" );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	CHECK( line_is( 0, "PPS 9.00V OK", 1, false ) );
	CHECK( line_is( 1, "9.00V", 2, false ) && line_is( 3, "1.50A", 2, false ) );
	console_exec( "5v" );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	CHECK( line_is( 0, "5V fixed", 1, false ) && line_is( 1, "5.00V", 2, false ) );
	CHECK( line_is( 3, "1.00A", 2, false ) );
	(void)take_text();
}

static void test_setvi( void )
{
	start_5v();
	open_setvi();
	CHECK( line_is( 0, "Set V/I", 1, false ) );
	CHECK( line_is( 1, "5.00V", 2, true ) && line_is( 3, "1.00A", 2, false ) );
	CHECK( line_is( 6, "both: V/I", 1, false ) );

	// One step up; no Request before 1 s, one Request after 1 s.
	int n = stub_ntx;
	key( KEY_FWD, KEV_SHORT );
	CHECK( line_is( 1, "5.10V", 2, true ) );
	run( PANEL_COMMIT_MS ); // to 999 ms after the change
	CHECK( stub_ntx == n && !s_pe.targetPending );
	run( 1 ); // 1000 ms: ctl_set_pps()
	CHECK( stub_ntx == n && s_pe.targetPending );
	run( 1 ); // the Request goes in the next policy step
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 4, 5100, 1000 ) );
	accept_and_ready();
	run( 2000 );
	CHECK( stub_ntx == n + 1 );
	CHECK( s_pe.active.kind == CT_PPS && s_pe.active.mv == 5100 && s_pe.active.ma == 1000 );

	// Repeat ticks and short presses: the commit time restarts at each
	// change; one Request for the last value.
	n = stub_ntx;
	keys( KEY_FWD, KEV_REPEAT, 5 );
	run( 500 );
	keys( KEY_BACK, KEV_SHORT, 2 );
	run( 500 );
	CHECK( stub_ntx == n );
	CHECK( line_is( 1, "5.40V", 2, true ) );
	run( 502 ); // the Request goes in the last pass
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 4, 5400, 1000 ) );
	accept_and_ready();

	// Both keys briefly: current selected. Clamp at 1.00 A and at the
	// limit of the APDO (3.00 A at 5.40 V).
	key( KEY_BOTH, KEV_SHORT );
	CHECK( line_is( 1, "5.40V", 2, false ) && line_is( 3, "1.00A", 2, true ) );
	key( KEY_BACK, KEV_SHORT );
	CHECK( line_is( 3, "1.00A", 2, true ) );
	keys( KEY_FWD, KEV_REPEAT, 60 );
	CHECK( line_is( 3, "3.00A", 2, true ) );

	// Voltage up to 5.90 V keeps 3.00 A; the next step (APDO 5 only) cuts
	// the current to 2.75 A (D3).
	key( KEY_BOTH, KEV_SHORT );
	keys( KEY_FWD, KEV_SHORT, 5 );
	CHECK( line_is( 1, "5.90V", 2, true ) && line_is( 3, "3.00A", 2, false ) );
	key( KEY_FWD, KEV_SHORT );
	CHECK( line_is( 1, "6.00V", 2, true ) && line_is( 3, "2.75A", 2, false ) );
	// Down again: the current stays at 2.75 A.
	key( KEY_BACK, KEV_SHORT );
	CHECK( line_is( 1, "5.90V", 2, true ) && line_is( 3, "2.75A", 2, false ) );

	// Clamp at both ends of the range.
	keys( KEY_FWD, KEV_REPEAT, 100 );
	CHECK( line_is( 1, "11.00V", 2, true ) );
	keys( KEY_BACK, KEV_REPEAT, 100 );
	char t[VIEW_MAX + 1];
	view_volts( MIN_MV, t );
	CHECK( line_is( 1, t, 2, true ) );
	key( KEY_BACK, KEV_SHORT );
	CHECK( line_is( 1, t, 2, true ) );
	n = stub_ntx;
	run( PANEL_COMMIT_MS + 2 );
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 4, MIN_MV, 2750 ) );
	accept_and_ready();
	// A press at the end of the range changes nothing: no Request.
	n = stub_ntx;
	key( KEY_BACK, KEV_SHORT );
	run( 2 * PANEL_COMMIT_MS );
	CHECK( stub_ntx == n );

	// A long press of one key does nothing here (D1); both held: home.
	key( KEY_FWD, KEV_LONG );
	key( KEY_BACK, KEV_LONG );
	CHECK( line_is( 0, "Set V/I", 1, false ) );
	key( KEY_BOTH, KEV_LONG );
	view_volts( MIN_MV, t );
	char st[VIEW_MAX + 1] = "PPS ";
	strcat( st, t );
	strcat( st, " OK" );
	CHECK( line_is( 0, st, 1, false ) );
	CHECK( line_is( 1, t, 2, false ) && line_is( 3, "2.75A", 2, false ) );
	CHECK( line_is( 6, "Scan charger", 1, false ) && line_is( 7, "Set V/I", 1, true ) );
	(void)take_text();
}

static void test_setvi_commit( void )
{
	// BUSY at the commit time: the commit goes in a later pass. The open
	// edit stays on the screen while a shell request runs.
	start_5v();
	open_setvi();
	key( KEY_FWD, KEV_SHORT );
	key( KEY_FWD, KEV_SHORT );
	run( PANEL_COMMIT_MS - 1 );
	console_exec( "set 9 1.5" );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	int n = stub_ntx;
	run( 3 ); // commit due: BUSY
	CHECK( stub_ntx == n && line_is( 1, "5.20V", 2, true ) );
	accept_and_ready();
	CHECK( s_pe.active.mv == 9000 );
	panel_step( stub_now ); // commit now accepted
	step();
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 4, 5200, 1000 ) );
	accept_and_ready();
	key( KEY_BOTH, KEV_LONG );
	CHECK( line_is( 0, "PPS 5.20V OK", 1, false ) );

	// The edit stays open after the user leaves Set V/I before the commit.
	open_setvi();
	key( KEY_FWD, KEV_SHORT );
	key( KEY_BOTH, KEV_LONG );
	CHECK( line_is( 1, "5.30V", 2, false ) );
	n = stub_ntx;
	run( PANEL_COMMIT_MS + 2 );
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 4, 5300, 1000 ) );
	accept_and_ready();

	// REFUSED shows on home: the charger drops its APDOs before the commit.
	open_setvi();
	key( KEY_FWD, KEV_SHORT );
	key( KEY_BOTH, KEV_LONG );
	give_caps( BENCH_PDO, 3, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	CHECK( s_pe.active.kind == CT_FIXED );
	n = stub_ntx;
	run( PANEL_COMMIT_MS + 2 );
	CHECK( stub_ntx == n );
	CHECK( line_is( 0, "REFUSED", 1, false ) );
	run( 3000 );
	CHECK( line_is( 0, "REFUSED", 1, false ) );
	// With no PPS range the set point does not move.
	open_setvi();
	CHECK( line_is( 5, "no PPS", 1, false ) );
	key( KEY_FWD, KEV_SHORT );
	CHECK( line_is( 1, "5.00V", 2, true ) );
	run( 2 * PANEL_COMMIT_MS );
	CHECK( stub_ntx == n );
	// New capabilities end the REFUSED text.
	key( KEY_BOTH, KEV_LONG );
	CHECK( line_is( 0, "REFUSED", 1, false ) );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	CHECK( line_is( 0, "5V fixed", 1, false ) );
	(void)take_text();
}

// Raw keys through keys_step() into the panel, one pass per ms.
static uint8_t s_raw;
static void run_keys( uint8_t raw, uint32_t ms )
{
	for ( uint32_t i = 0; i < ms; i++ )
	{
		key_ev_t ev;
		step();
		if ( keys_step( raw, stub_now, &ev ) )
			panel_key( &ev, stub_now );
		panel_step( stub_now );
		stub_now++;
	}
	s_raw = raw;
}

// The long press that opens a screen does nothing more in that screen.
static void test_keys_to_panel( void )
{
	start_5v();
	keys_init( 0, stub_now );
	run_keys( KEYS_RAW_FWD, 100 ); // cursor to "Set V/I"
	run_keys( 0, 100 );
	CHECK( line_is( 7, "Set V/I", 1, true ) );
	int n = stub_ntx;
	run_keys( KEYS_RAW_FWD, 1500 ); // long: open, then repeat ticks
	run_keys( 0, 2000 );
	CHECK( line_is( 0, "Set V/I", 1, false ) && line_is( 1, "5.00V", 2, true ) );
	CHECK( stub_ntx == n && !s_pe.targetPending );
	// A new hold repeats; a short press steps.
	run_keys( KEYS_RAW_FWD, 1000 ); // ticks at 520, 670, 820, 970 ms
	run_keys( 0, 50 );
	CHECK( line_is( 1, "5.40V", 2, true ) );
	run_keys( KEYS_RAW_BACK, 100 );
	run_keys( 0, 50 );
	CHECK( line_is( 1, "5.30V", 2, true ) );
	for ( int i = 0; i < 2000 && stub_ntx == n; i++ )
		run_keys( 0, 1 );
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 4, 5300, 1000 ) );
	accept_and_ready();
	// Both keys held: home, with no step and no cursor move.
	run_keys( KEYS_RAW_FWD | KEYS_RAW_BACK, 1500 );
	run_keys( KEYS_RAW_BACK, 500 );
	run_keys( 0, 50 );
	CHECK( line_is( 1, "5.30V", 2, false ) && line_is( 7, "Set V/I", 1, true ) );
	run_keys( 0, 2 * PANEL_COMMIT_MS );
	CHECK( stub_ntx == n + 1 );
	// Scan: open with a long fwd, home with a long back; no cursor move.
	run_keys( KEYS_RAW_BACK, 100 );
	run_keys( 0, 100 );
	CHECK( line_is( 6, "Scan charger", 1, true ) );
	run_keys( KEYS_RAW_FWD, 1500 );
	run_keys( 0, 100 );
	CHECK( line_is( 0, "Scan charger", 1, false ) );
	run_keys( KEYS_RAW_BACK, 1500 );
	run_keys( 0, 100 );
	// Home (the PD side is not checked here: no source answers).
	CHECK( line_is( 6, "Scan charger", 1, true ) && line_is( 7, "Set V/I", 1, false ) );
	CHECK( !line_eq( 0, "Scan charger", 1, false ) && s_raw == 0 );
	(void)take_text();
}

// A charger with a gap between two APDOs: a voltage step skips the gap.
static void test_gap( void )
{
	// Fixed 5 V, PPS 3.3-5.9 V 3.00 A, PPS 9.0-11.0 V 2.00 A.
	static const uint32_t caps[3] = { 0x0801912cu, 0xc076213cu, 0xc0dc5a28u };
	start_5v();
	give_caps( caps, 3, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	open_setvi();
	key( KEY_BOTH, KEV_SHORT );
	keys( KEY_FWD, KEV_SHORT, 20 ); // 2.00 A
	key( KEY_BOTH, KEV_SHORT );
	keys( KEY_FWD, KEV_SHORT, 9 );
	CHECK( line_is( 1, "5.90V", 2, true ) && line_is( 3, "2.00A", 2, false ) );
	key( KEY_FWD, KEV_SHORT );
	CHECK( line_is( 1, "9.00V", 2, true ) && line_is( 3, "2.00A", 2, false ) );
	key( KEY_BACK, KEV_SHORT );
	CHECK( line_is( 1, "5.90V", 2, true ) );
	int n = stub_ntx;
	run( PANEL_COMMIT_MS + 2 );
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 2, 5900, 2000 ) );
	accept_and_ready();
	(void)take_text();
}

static void test_scan( void )
{
	// Scan: "scanning", then the PDO rows; the set point goes again.
	start_5v();
	key( KEY_FWD, KEV_LONG ); // cursor on "Scan charger"
	CHECK( line_is( 0, "Scan charger", 1, false ) && line_is( 1, "scanning", 1, false ) );
	int n = stub_ntx;
	pass();
	CHECK( stub_ntx == n + 1 && pd_is_ctrl( last_tx()->header, PD_CTRL_GET_SOURCE_CAP ) );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	pass();
	CHECK( last_tx()->obj[0] == 0x1104B12Cu );
	CHECK( line_is( 1, "F 5.00V 3.00A", 1, false ) && line_is( 4, "P3.3-5.9V 3.00A", 1, false ) );
	CHECK( line_is( 5, "P3.3-11.0V 2.75A", 1, false ) && line_is( 6, "", 1, false ) );
	CHECK( line_is( 7, "", 1, false ) );
	accept_and_ready();
	run( 100 );
	CHECK( stub_ntx == n + 2 ); // no second scan
	// Long back: home.
	key( KEY_BACK, KEV_LONG );
	CHECK( line_is( 0, "5V fixed", 1, false ) && line_is( 1, "5.00V", 2, false ) );

	// No answer: timeout.
	key( KEY_FWD, KEV_LONG );
	pass();
	run( T_SENDER_RESPONSE_MS + 2 );
	CHECK( s_pe.state == PE_READY && line_is( 1, "no answer", 1, false ) );
	CHECK( line_is( 2, "", 1, false ) );
	// Not_Supported.
	key( KEY_BACK, KEV_LONG );
	key( KEY_FWD, KEV_LONG );
	pass();
	stub_rx_ctrl( PD_CTRL_NOT_SUPPORTED );
	pass();
	CHECK( line_is( 1, "not supported", 1, false ) );
	CHECK( line_is( 2, "", 1, false ) ); // the home value is not left here
	key( KEY_BACK, KEV_LONG );

	// BUSY: the scan goes when the negotiation ends.
	console_exec( "set 9 1.5" );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	n = stub_ntx;
	key( KEY_FWD, KEV_LONG );
	panel_step( stub_now );
	CHECK( line_is( 1, "scanning", 1, false ) && stub_ntx == n && !s_pe.srcCapDue );
	accept_and_ready();
	panel_step( stub_now );
	CHECK( s_pe.srcCapDue );
	pass();
	CHECK( stub_ntx == n + 1 && pd_is_ctrl( last_tx()->header, PD_CTRL_GET_SOURCE_CAP ) );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	pass();
	CHECK( last_tx()->obj[0] == 0x5103841Eu ); // the PPS set point again
	CHECK( line_is( 5, "P3.3-11.0V 2.75A", 1, false ) );

	// No caps yet: "waiting".
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0 );
	panel_init( stub_now );
	pass();
	CHECK( line_is( 0, "waiting", 1, false ) && line_is( 5, "no PPS", 1, false ) );
	key( KEY_FWD, KEV_LONG );
	CHECK( line_is( 1, "waiting", 1, false ) );
	// The scan goes when the capabilities have come.
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	int m = stub_ntx;
	pass();
	pass();
	CHECK( stub_ntx == m + 1 && pd_is_ctrl( last_tx()->header, PD_CTRL_GET_SOURCE_CAP ) );
	CHECK( line_is( 1, "scanning", 1, false ) );
	(void)take_text();
}

int main( void )
{
	test_view();
	test_home_menu();
	test_setvi();
	test_setvi_commit();
	test_gap();
	test_keys_to_panel();
	test_scan();
	return test_summary();
}
