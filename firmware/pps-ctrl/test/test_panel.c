// Host tests for src/app/panel and src/app/view with the PHY stub.
//
// - Golden frames (control panel D29): the full 128x64 frame of each
//   screen state is equal to the frame that the canvas renderer drew
//   (test/golden/*.pbm, see test/golden/SOURCE.txt).
// - Field checks: the behaviour tests (steps, clamp, D3 current cut, 1 s
//   commit, BUSY retry, menu, scroll) compare one field of the frame with
//   the same field drawn by gfx here, at the canvas coordinates.
// Build and run: "make test" in firmware/pps-ctrl/ (built with
// -DPANEL_TEST_ITEM: one more menu item, "Test item"; at floor 0 and at
// floor 4000).

#include <dirent.h>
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

#ifndef GOLDEN_DIR
#define GOLDEN_DIR "test/golden"
#endif

// Lowest set point voltage of the owner charger with this build's floor.
#define MIN_MV ( PPS_V_FLOOR_MV > 3300u ? PPS_V_FLOOR_MV : 3300u )
// Range texts of the owner charger and of the 7-PDO charger (floor 0 or
// floor 4000 builds).
#define OWN_R1  ( PPS_V_FLOOR_MV == 4000u ? "4.0-11.0V" : "3.3-11.0V" )
#define FULL_R1 ( PPS_V_FLOOR_MV == 4000u ? "4.0-21.0V" : "3.3-21.0V" )

// 7-PDO charger of the canvas (D30): fixed 5, 9, 12, 15 V 3 A, 20 V 5 A,
// PPS 3.3-11.0 V 5 A, PPS 3.3-21.0 V 5 A.
static const uint32_t FULL_PDO[7] = { 0x0001912cu, 0x0002d12cu, 0x0003c12cu, 0x0004b12cu, 0x000641f4u,
	0xc0dc2164u, 0xc1a42164u };
static const char *const FULL_ROWS[7] = { "F 5.00V 3.00A", "F 9.00V 3.00A", "F 12.00V 3.00A",
	"F 15.00V 3.00A", "F 20.00V 5.00A", "P3.3-11.0V 5.00A", "P3.3-21.0V 5.00A" };
static const char *const OWN_ROWS[5] = { "F 5.00V 3.00A", "F 9.00V 3.00A", "F 12.00V 2.50A",
	"P3.3-5.9V 3.00A", "P3.3-11.0V 2.75A" };

static int s_testOpened;

// The extra menu item of the test build.
void panel_test_open( uint32_t now )
{
	(void)now;
	s_testOpened++;
}

// ---------------------------------------------------------------- loop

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

// Attach and a 5 V contract with caps (n PDOs), then the panel.
static void start_caps( const uint32_t *pdo, uint8_t n )
{
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0 );
	console_init();
	step();
	give_caps( pdo, n, BENCH_CAPS_HDR );
	step();
	accept_and_ready();
	if ( s_pe.state == PE_WAIT_SRC_CAP )
	{
		// Caps with no APDO: one Get_Source_Cap (fix A); the source sends
		// the same caps again.
		give_caps( pdo, n, BENCH_CAPS_HDR );
		step();
		accept_and_ready();
	}
	CHECK( s_pe.state == PE_READY && s_pe.active.kind == CT_FIXED );
	panel_init( stub_now );
	pass();
	(void)take_text();
}

static void start_5v( void )
{
	start_caps( BENCH_PDO, 5 );
}

// A shell set point, accepted.
static void shell_set( const char *cmd )
{
	console_exec( cmd );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	(void)take_text();
}

// ---------------------------------------------------------------- fields

static gfx_t s_want;

// Compare the box [x0, x1) x [y0, y1) of the panel frame with s_want.
static bool box_eq( int x0, int y0, int x1, int y1 )
{
	const gfx_t *g = panel_gfx();
	for ( int y = y0; y < y1; y++ )
		for ( int x = x0; x < x1; x++ )
			if ( gfx_get( g, (uint8_t)x, (uint8_t)y ) != gfx_get( &s_want, (uint8_t)x, (uint8_t)y ) )
				return false;
	return true;
}

static bool said( bool ok, const char *field, const char *t1, const char *t2 )
{
	if ( !ok )
		printf( "  %s is not \"%s\"%s%s\n", field, t1, t2 ? " / " : "", t2 ? t2 : "" );
	return ok;
}

static uint8_t centre_adv( const char *s )
{
	return (uint8_t)( ( GFX_W - gfx_text_w( s ) ) / 2 );
}

static uint8_t centre_ink( const char *s )
{
	return (uint8_t)( ( GFX_W - ( gfx_text_w( s ) - 1 ) ) / 2 );
}

// Home: V (7-seg at 2, 0) and I (7-seg at 2, 27).
static bool home_v( const char *t )
{
	gfx_init( &s_want );
	gfx_seg7( &s_want, 2, 0, t, true );
	return said( box_eq( 0, 0, 72, 22 ), "home V", t, 0 );
}

static bool home_i( const char *t )
{
	gfx_init( &s_want );
	gfx_seg7( &s_want, 2, 27, t, true );
	return said( box_eq( 0, 22, 72, 49 ), "home I", t, 0 );
}

// Home right column: status word (74, 0), contract voltage (74, 9) and
// current (74, 18).
static bool state_is( const char *st, const char *cv, const char *ci )
{
	gfx_init( &s_want );
	gfx_text( &s_want, 74, 0, st, true );
	gfx_text( &s_want, 74, 9, cv, true );
	gfx_text( &s_want, 74, 18, ci, true );
	bool ok = box_eq( 74, 0, 128, 27 );
	if ( !ok )
		printf( "  state is not \"%s\" / \"%s\" / \"%s\"\n", st, cv, ci );
	return ok;
}

// Home right column: the rule at y 27, range lines (74, 30) and (74, 39).
static bool home_range( const char *l1, const char *l2 )
{
	gfx_init( &s_want );
	gfx_fill( &s_want, 74, 27, 54, 1, true );
	gfx_text( &s_want, 74, 30, l1, true );
	gfx_text( &s_want, 74, 39, l2, true );
	return said( box_eq( 74, 27, 128, 49 ), "home range", l1, l2 );
}

// Home menu row: "< label >" at y 56, centred on the advance width.
static bool menu_is( const char *label )
{
	char row[32];
	snprintf( row, sizeof( row ), "< %s >", label );
	gfx_init( &s_want );
	gfx_text( &s_want, centre_adv( row ), 56, row, true );
	return said( box_eq( 0, 49, 128, 64 ), "menu row", row, 0 );
}

// Set V/I value at row y (V 1, I 24); sel: in the rounded box.
static bool setvi_val( uint8_t y, const char *t, bool sel )
{
	gfx_init( &s_want );
	if ( sel )
		gfx_fill_round( &s_want, 0, (uint8_t)( y - 1 ), (uint8_t)( gfx_seg7_w( t ) - 2 + 4 ), 23 );
	gfx_seg7( &s_want, 2, y, t, !sel );
	return said( box_eq( 0, y - 1, 72, y + 22 ), y == 1 ? "Set V/I V" : "Set V/I I", t, sel ? "selected" : 0 );
}
#define sv_v( t, sel ) setvi_val( 1, t, sel )
#define sv_i( t, sel ) setvi_val( 24, t, sel )

// Set V/I right column: title, range lines; the hint row.
static bool setvi_side( const char *r1, const char *r2 )
{
	gfx_init( &s_want );
	gfx_text( &s_want, 74, 8, "Set V/I", true );
	gfx_text( &s_want, 74, 24, r1, true );
	gfx_text( &s_want, 74, 34, r2, true );
	gfx_text( &s_want, centre_ink( "both: V/I" ), 56, "both: V/I", true );
	bool ok = box_eq( 74, 0, 128, 46 ) && box_eq( 0, 46, 128, 64 );
	return said( ok, "Set V/I title, range and hint", r1, r2 );
}

static void draw_heading( void )
{
	gfx_init( &s_want );
	gfx_fill_round( &s_want, 0, 0, 128, 10 );
	gfx_text( &s_want, centre_ink( "Scan charger" ), 1, "Scan charger", false );
}

// Scan screen with a status text.
static bool scan_msg_is( const char *t )
{
	draw_heading();
	gfx_text( &s_want, centre_ink( t ), 33, t, true );
	return said( box_eq( 0, 0, 128, 64 ), "scan status", t, 0 );
}

// Scan list: rows first .. first + 4 of n, and the scroll bar.
static bool scan_list_is( const char *const *rows, int n, int first )
{
	draw_heading();
	for ( int k = 0; k < 5 && first + k < n; k++ )
	{
		gfx_fill( &s_want, 0, (uint8_t)( 18 + 8 * k + 2 ), 3, 3, true );
		gfx_text( &s_want, 6, (uint8_t)( 18 + 8 * k ), rows[first + k], true );
	}
	if ( n > 5 )
	{
		for ( int y = 0; y < 40; y += 2 )
			gfx_fill( &s_want, 126, (uint8_t)( 18 + y ), 1, 1, true );
		int th = 40 * 5 / n;
		if ( th < 6 )
			th = 6;
		gfx_fill( &s_want, 125, (uint8_t)( 18 + ( 40 - th ) * first / ( n - 5 ) ), 3, (uint8_t)th, true );
	}
	return said( box_eq( 0, 0, 128, 64 ), "scan list from row", rows[first], 0 );
}

// The screen now: home (rule at y 23), Set V/I (title), scan (heading).
static bool on_home( void )
{
	return gfx_get( panel_gfx(), 100, 27 ) && !gfx_get( panel_gfx(), 64, 0 );
}

static bool on_setvi( void )
{
	gfx_init( &s_want );
	gfx_text( &s_want, 74, 8, "Set V/I", true );
	return box_eq( 74, 0, 128, 23 );
}

static bool on_scan( void )
{
	draw_heading();
	return box_eq( 0, 0, 128, 10 );
}

static void open_setvi( void )
{
	for ( int i = 0; i < 8 && !on_setvi(); i++ )
	{
		gfx_init( &s_want );
		char row[32] = "< Set V/I >";
		gfx_text( &s_want, centre_adv( row ), 56, row, true );
		if ( box_eq( 0, 49, 128, 64 ) )
			key( KEY_FWD, KEV_LONG );
		else
			key( KEY_FWD, KEV_SHORT );
	}
	CHECK( on_setvi() );
}

// No change: no chunk is drawn again.
static bool no_redraw( void )
{
	panel_gfx()->dirty = 0;
	run( 50 );
	return panel_gfx()->dirty == 0;
}

// ---------------------------------------------------------------- view

static void test_view( void )
{
	char a[VIEW_MAX + 1], b[VIEW_MAX + 1], c[VIEW_MAX + 1];
	pe_t pe;
	pe_init( &pe );
	view_contract( &pe, PE_REQ_OK, a, b, c );
	CHECK( strcmp( a, "waiting" ) == 0 && b[0] == 0 && c[0] == 0 );

	bring_up();
	// Fixed 5 V: the contract current is the PDO 1 maximum (3.00 A).
	view_contract( &s_pe, PE_REQ_OK, a, b, c );
	CHECK( strcmp( a, "5V fixed" ) == 0 && strcmp( b, "5.00V" ) == 0 && strcmp( c, "3.00A" ) == 0 );
	view_contract( &s_pe, PE_REQ_REFUSED, a, b, c );
	CHECK( strcmp( a, "REFUSED" ) == 0 && strcmp( b, "5.00V" ) == 0 && strcmp( c, "3.00A" ) == 0 );
	view_contract( &s_pe, PE_REQ_REV20, a, b, c );
	CHECK( strcmp( a, "REFUSED" ) == 0 );
	view_contract( &s_pe, PE_REQ_NO_CAPS, a, b, c );
	CHECK( strcmp( a, "5V fixed" ) == 0 );
	view_contract( &pe, PE_REQ_REFUSED, a, b, c ); // no contract: blank lines
	CHECK( strcmp( a, "REFUSED" ) == 0 && b[0] == 0 && c[0] == 0 );

	console_exec( "set 9 1.5" );
	view_contract( &s_pe, PE_REQ_OK, a, b, c );
	CHECK( strcmp( a, "5V fixed" ) == 0 );
	step();
	accept_and_ready();
	view_contract( &s_pe, PE_REQ_OK, a, b, c );
	CHECK( strcmp( a, "PPS OK" ) == 0 && strcmp( b, "9.00V" ) == 0 && strcmp( c, "1.50A" ) == 0 );
	console_exec( "set 5 1.5" );
	view_contract( &s_pe, PE_REQ_OK, a, b, c );
	CHECK( strcmp( a, "PPS" ) == 0 && strcmp( b, "9.00V" ) == 0 ); // Request pending

	view_volts( 9000, a );
	CHECK( strcmp( a, "9.00V" ) == 0 );
	view_volts( 11000, a );
	CHECK( strcmp( a, "11.00V" ) == 0 );
	view_volts( 3300, a );
	CHECK( strcmp( a, "3.30V" ) == 0 );
	view_amps( 1500, a );
	CHECK( strcmp( a, "1.50A" ) == 0 );
	view_amps( 50, a );
	CHECK( strcmp( a, "0.05A" ) == 0 );

	pps_range_t r;
	pd_pps_range( BENCH_PDO, 5, &r );
	view_range( &r, a, b );
	CHECK( strcmp( a, OWN_R1 ) == 0 && strcmp( b, "max 3.00A" ) == 0 );
	pd_pps_range( BENCH_PDO, 3, &r );
	view_range( &r, a, b );
	CHECK( strcmp( a, "no PPS" ) == 0 && b[0] == 0 );

	for ( int i = 0; i < 5; i++ )
	{
		view_pdo( BENCH_PDO[i], a );
		CHECK( strcmp( a, OWN_ROWS[i] ) == 0 );
	}
	// The 7-PDO fixture gives the canvas rows.
	for ( int i = 0; i < 7; i++ )
	{
		view_pdo( FULL_PDO[i], a );
		CHECK( strcmp( a, FULL_ROWS[i] ) == 0 );
	}
	// Variable 5-12 V 3 A, battery 5-12 V, other APDO (PD32 Tables 6.7-6.12).
	view_pdo( ( 2u << 30 ) | ( 240u << 20 ) | ( 100u << 10 ) | 300u, a );
	CHECK( strcmp( a, "V5.0-12.0V 3.00A" ) == 0 );
	view_pdo( ( 1u << 30 ) | ( 240u << 20 ) | ( 100u << 10 ) | 100u, a );
	CHECK( strcmp( a, "B5.0-12.0V" ) == 0 );
	view_pdo( 0xD0000000u, a );
	CHECK( strcmp( a, "APDO" ) == 0 );

	// The worst right-column texts fit in VIEW_COL characters: 21.00 V
	// on the 7-PDO charger.
	start_caps( FULL_PDO, 7 );
	shell_set( "set 21 5" );
	CHECK( s_pe.active.kind == CT_PPS && s_pe.active.mv == 21000 && s_pe.active.ma == 5000 );
	view_contract( &s_pe, PE_REQ_OK, a, b, c );
	CHECK( strcmp( a, "PPS OK" ) == 0 && strcmp( b, "21.00V" ) == 0 && strcmp( c, "5.00A" ) == 0 );
	CHECK( strlen( a ) <= VIEW_COL && strlen( b ) <= VIEW_COL && strlen( c ) <= VIEW_COL );
	CHECK( strlen( "REFUSED" ) <= VIEW_COL && strlen( "5V fixed" ) <= VIEW_COL );
	pd_pps_range( s_pe.pdo, s_pe.npdo, &r );
	view_range( &r, a, b );
	CHECK( strcmp( a, FULL_R1 ) == 0 && strcmp( b, "max 5.00A" ) == 0 );
	CHECK( strlen( "4.0-21.0V" ) <= VIEW_COL && strlen( a ) <= VIEW_COL && strlen( b ) <= VIEW_COL );
	(void)take_text();
}

// ---------------------------------------------------------------- goldens

#define FL_ANY  0 // both floors
#define FL_0    1 // floor 0 build only
#define FL_4000 2 // floor 4000 build only

// Owner charger, PPS 9.00 V 1.50 A.
static void g_own_9v( void )
{
	start_5v();
	shell_set( "set 9 1.5" );
	CHECK( s_pe.active.kind == CT_PPS && s_pe.active.mv == 9000 );
}

static void g_h4_side( void )
{
	g_own_9v();
	key( KEY_FWD, KEV_SHORT ); // cursor on "Set V/I"
}

static void g_h4_scan( void )
{
	g_own_9v();
}

static void g_setvi_v( void )
{
	g_own_9v();
	open_setvi();
}

static void g_setvi_i( void )
{
	g_setvi_v();
	key( KEY_BOTH, KEV_SHORT );
}

static void g_setvi_start( void )
{
	start_5v();
	open_setvi();
}

static void g_full_21v( void )
{
	start_caps( FULL_PDO, 7 );
	shell_set( "set 21 5" );
	CHECK( s_pe.active.kind == CT_PPS && s_pe.active.mv == 21000 );
}

static void g_setvi_worst( void )
{
	g_full_21v();
	open_setvi();
}

static void g_home_worst( void )
{
	g_full_21v();
	key( KEY_FWD, KEV_SHORT );
}

static void g_home_fixed( void )
{
	start_5v();
	key( KEY_FWD, KEV_SHORT );
}

static void g_home_waiting( void )
{
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0 );
	panel_init( stub_now );
	pass();
	key( KEY_FWD, KEV_SHORT );
	CHECK( s_pe.npdo == 0 );
}

// REFUSED (plan.md step 4b): PPS 9.00 V 1.50 A on the 7-PDO charger; Set
// V/I to 15.00 V; before the commit the owner charger caps come and the
// policy requests 9.00 V 1.50 A again; the commit gives PE_REQ_REFUSED.
// The state block shows the active contract (PPS 9.00 V 1.50 A).
static void refused_after_pps( void )
{
	start_caps( FULL_PDO, 7 );
	shell_set( "set 9 1.5" );
	open_setvi();
	keys( KEY_FWD, KEV_SHORT, 60 );
	CHECK( sv_v( "15.00V", true ) );
	key( KEY_BOTH, KEV_LONG ); // home, the edit stays open
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	pass();
	CHECK( last_tx()->obj[0] == 0x5103841Eu ); // 9.00 V 1.50 A on APDO 5
	accept_and_ready();
	int n = stub_ntx;
	run( PANEL_COMMIT_MS + 2 );
	CHECK( stub_ntx == n && s_pe.active.mv == 9000 && s_pe.target.mv == 9000 );
	CHECK( state_is( "REFUSED", "9.00V", "1.50A" ) && home_v( "9.00V" ) && home_i( "1.50A" ) );
	(void)take_text();
}

// REFUSED at fixed 5 V (the canvas frame, D18 normal case): on the 7-PDO
// charger at fixed 5 V, Set V/I to 15.00 V; the owner charger caps come
// (fixed 5 V again); the commit gives PE_REQ_REFUSED. The digits follow
// the target: the D2 start value.
static void g_home_refused( void )
{
	start_caps( FULL_PDO, 7 );
	open_setvi();
	keys( KEY_FWD, KEV_SHORT, 100 );
	CHECK( sv_v( "15.00V", true ) );
	key( KEY_BOTH, KEV_LONG );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	int n = stub_ntx;
	run( PANEL_COMMIT_MS + 2 );
	CHECK( stub_ntx == n && s_pe.active.kind == CT_FIXED );
	(void)take_text();
}

// After a refusal a new edit is open (home before its commit): REFUSED
// stays until that commit, and the digits show the edit. Not a golden
// (a corner case); a behaviour test.
static void test_refused_then_edit( void )
{
	g_home_refused();
	CHECK( state_is( "REFUSED", "5.00V", "3.00A" ) && home_v( "5.00V" ) && home_i( "1.00A" ) );
	int n = stub_ntx;
	open_setvi();
	keys( KEY_FWD, KEV_SHORT, 40 ); // 9.00 V
	key( KEY_BOTH, KEV_SHORT );
	keys( KEY_FWD, KEV_SHORT, 10 ); // 1.50 A
	key( KEY_BOTH, KEV_LONG );
	CHECK( state_is( "REFUSED", "5.00V", "3.00A" ) && home_v( "9.00V" ) && home_i( "1.50A" ) );
	CHECK( stub_ntx == n );
	run( PANEL_COMMIT_MS + 2 );
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 5, 9000, 1500 ) );
	accept_and_ready();
	panel_step( stub_now );
	CHECK( state_is( "PPS OK", "9.00V", "1.50A" ) );
	(void)take_text();
}

// Pending: active 9.00 V, the panel commit of 10.00 V sent, no PS_RDY yet.
static void g_home_pending( void )
{
	g_own_9v();
	open_setvi();
	keys( KEY_FWD, KEV_SHORT, 10 );
	key( KEY_BOTH, KEV_LONG );
	int n = stub_ntx;
	for ( int i = 0; i < 2 * (int)PANEL_COMMIT_MS && stub_ntx == n; i++ )
		run( 1 );
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 5, 10000, 1500 ) );
	CHECK( s_pe.state == PE_WAIT_ACCEPT && s_pe.targetPending && s_pe.active.mv == 9000 );
}

static void g_setvi_nopps( void )
{
	start_caps( BENCH_PDO, 3 );
	open_setvi();
}

static void g_scanning( void )
{
	start_5v();
	key( KEY_FWD, KEV_LONG );
}

static void g_scan_own( void )
{
	g_scanning();
	pass();
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	panel_step( stub_now );
}

static void g_scan_full( void )
{
	start_caps( FULL_PDO, 7 );
	key( KEY_FWD, KEV_LONG );
	pass();
	give_caps( FULL_PDO, 7, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	panel_step( stub_now );
}

static void g_scan_full_end( void )
{
	g_scan_full();
	keys( KEY_FWD, KEV_SHORT, 2 );
}

static void g_scan_noanswer( void )
{
	g_scanning();
	pass();
	run( T_SENDER_RESPONSE_MS + 2 );
	CHECK( s_pe.srcCapResult == SCR_TIMEOUT );
}

static void g_scan_notsup( void )
{
	g_scanning();
	pass();
	stub_rx_ctrl( PD_CTRL_NOT_SUPPORTED );
	pass();
	CHECK( s_pe.srcCapResult == SCR_NOT_SUP );
}

static void g_scan_waiting( void )
{
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0 );
	panel_init( stub_now );
	pass();
	key( KEY_FWD, KEV_LONG );
}

typedef struct
{
	const char *id;
	uint8_t floor; // FL_*
	void ( *setup )( void );
} golden_t;

// All frames in test/golden/ (test_golden_files() checks the folder).
static const golden_t s_golden[] = {
	// Canvas frames (floor 4000) and their floor 0 twins.
	{ "home-h4-side-state-one-row", FL_4000, g_h4_side },
	{ "home-h4-side-state-one-row-f0", FL_0, g_h4_side },
	{ "home-h4-cursor-scan", FL_4000, g_h4_scan },
	{ "home-h4-cursor-scan-f0", FL_0, g_h4_scan },
	{ "setvi-v-selected-rounded", FL_4000, g_setvi_v },
	{ "setvi-v-selected-rounded-f0", FL_0, g_setvi_v },
	{ "setvi-i-selected", FL_4000, g_setvi_i },
	{ "setvi-i-selected-f0", FL_0, g_setvi_i },
	{ "setvi-start-5v", FL_4000, g_setvi_start },
	{ "setvi-start-5v-f0", FL_0, g_setvi_start },
	{ "setvi-worst-21v", FL_4000, g_setvi_worst },
	{ "setvi-worst-21v-f0", FL_0, g_setvi_worst },
	// H4 home states (golden-only frames).
	{ "home-h4-waiting", FL_ANY, g_home_waiting },
	{ "home-h4-5v-fixed", FL_4000, g_home_fixed },
	{ "home-h4-5v-fixed-f0", FL_0, g_home_fixed },
	{ "home-h4-refused", FL_4000, g_home_refused },
	{ "home-h4-refused-f0", FL_0, g_home_refused },
	{ "home-h4-refused-pps", FL_4000, refused_after_pps },
	{ "home-h4-refused-pps-f0", FL_0, refused_after_pps },
	{ "home-h4-pending", FL_4000, g_home_pending },
	{ "home-h4-pending-f0", FL_0, g_home_pending },
	{ "home-h4-worst-21v", FL_4000, g_home_worst },
	{ "home-h4-worst-21v-f0", FL_0, g_home_worst },
	{ "setvi-no-pps", FL_ANY, g_setvi_nopps },
	// Scan frames (canvas, no range text).
	{ "scan-scanning", FL_ANY, g_scanning },
	{ "scan-owner-5-pdos", FL_ANY, g_scan_own },
	{ "scan-full-7-pdos", FL_ANY, g_scan_full },
	{ "scan-full-7-pdos-end", FL_ANY, g_scan_full_end },
	{ "scan-no-answer", FL_ANY, g_scan_noanswer },
	{ "scan-not-supported", FL_ANY, g_scan_notsup },
	{ "scan-waiting", FL_ANY, g_scan_waiting },
};
#define N_GOLDEN ( (int)( sizeof( s_golden ) / sizeof( s_golden[0] ) ) )

// Compare the panel frame with GOLDEN_DIR/<id>.pbm (P1, 128 x 64). A
// missing or short file fails.
static bool golden_eq( const char *id )
{
	char path[256];
	snprintf( path, sizeof( path ), "%s/%s.pbm", GOLDEN_DIR, id );
	FILE *f = fopen( path, "r" );
	if ( !f )
	{
		printf( "  golden %s: cannot open\n", path );
		return false;
	}
	int w = 0, h = 0;
	char magic[3] = { 0 };
	bool ok = fscanf( f, "%2s %d %d", magic, &w, &h ) == 3 && strcmp( magic, "P1" ) == 0 && w == GFX_W &&
		h == GFX_H;
	int bad = 0, n = 0;
	for ( int y = 0; ok && y < GFX_H; y++ )
		for ( int x = 0; ok && x < GFX_W; x++ )
		{
			int c;
			do
				c = fgetc( f );
			while ( c == ' ' || c == '\n' || c == '\r' || c == '\t' );
			if ( c != '0' && c != '1' )
			{
				ok = false;
				break;
			}
			n++;
			bool want = c == '1';
			bool got = gfx_get( panel_gfx(), (uint8_t)x, (uint8_t)y );
			if ( want != got )
			{
				if ( bad < 5 )
					printf( "  golden %s: pixel %d,%d golden %d panel %d\n", id, x, y, want, got );
				bad++;
			}
		}
	fclose( f );
	if ( !ok || n != GFX_W * GFX_H )
	{
		printf( "  golden %s: bad or short file\n", path );
		return false;
	}
	if ( bad )
		printf( "  golden %s: %d of %d pixels differ\n", id, bad, n );
	return bad == 0;
}

static void test_goldens( void )
{
	int compared = 0;
	for ( int i = 0; i < N_GOLDEN; i++ )
	{
		uint8_t fl = s_golden[i].floor;
		bool here = fl == FL_ANY || ( fl == FL_0 && PPS_V_FLOOR_MV == 0u ) ||
			( fl == FL_4000 && PPS_V_FLOOR_MV == 4000u );
		if ( !here )
			continue;
		s_golden[i].setup();
		CHECK( golden_eq( s_golden[i].id ) );
		compared++;
	}
	// 9 frames for both floors, 11 per floor.
	if ( PPS_V_FLOOR_MV == 0u || PPS_V_FLOOR_MV == 4000u )
		CHECK( compared == 20 );
	printf( "golden frames compared: %d (floor %u)\n", compared, (unsigned)PPS_V_FLOOR_MV );
	(void)take_text();
}

// Each file in the golden folder is on the list, and each list entry has
// a file.
static void test_golden_files( void )
{
	DIR *d = opendir( GOLDEN_DIR );
	CHECK( d != 0 );
	if ( !d )
		return;
	int files = 0;
	struct dirent *e;
	while ( ( e = readdir( d ) ) != 0 )
	{
		size_t len = strlen( e->d_name );
		if ( len < 5 || strcmp( e->d_name + len - 4, ".pbm" ) != 0 )
			continue;
		files++;
		bool listed = false;
		for ( int i = 0; i < N_GOLDEN; i++ )
			if ( strlen( s_golden[i].id ) == len - 4 && strncmp( s_golden[i].id, e->d_name, len - 4 ) == 0 )
				listed = true;
		if ( !listed )
			printf( "  golden file %s is not in the list\n", e->d_name );
		CHECK( listed );
	}
	closedir( d );
	CHECK( files == N_GOLDEN );
}

// ---------------------------------------------------------------- behaviour

static void test_home_menu( void )
{
	start_5v();
	// Home: start value 5.00 V / 1.00 A (D2), state, range, menu row.
	CHECK( on_home() && home_v( "5.00V" ) && home_i( "1.00A" ) );
	CHECK( state_is( "5V fixed", "5.00V", "3.00A" ) && home_range( OWN_R1, "max 3.00A" ) );
	CHECK( menu_is( "Scan charger" ) );
	CHECK( no_redraw() );

	// One menu row: next, next (the test item), wrap; previous wraps.
	key( KEY_FWD, KEV_SHORT );
	CHECK( menu_is( "Set V/I" ) );
	key( KEY_FWD, KEV_SHORT );
	CHECK( menu_is( "Test item" ) );
	key( KEY_FWD, KEV_SHORT );
	CHECK( menu_is( "Scan charger" ) );
	key( KEY_BACK, KEV_SHORT );
	CHECK( menu_is( "Test item" ) );
	// Only the menu row changed.
	CHECK( state_is( "5V fixed", "5.00V", "3.00A" ) && home_v( "5.00V" ) );
	// A repeat, a both-keys event and a long back do nothing here.
	key( KEY_FWD, KEV_REPEAT );
	key( KEY_BACK, KEV_REPEAT );
	key( KEY_BOTH, KEV_SHORT );
	key( KEY_BOTH, KEV_LONG );
	key( KEY_BACK, KEV_LONG );
	CHECK( on_home() && menu_is( "Test item" ) );
	// Long fwd opens the item.
	s_testOpened = 0;
	key( KEY_FWD, KEV_LONG );
	CHECK( s_testOpened == 1 );

	// A shell set point shows on home (no open edit).
	shell_set( "set 9 1.5" );
	CHECK( state_is( "PPS OK", "9.00V", "1.50A" ) && home_v( "9.00V" ) && home_i( "1.50A" ) );
	shell_set( "5v" );
	CHECK( state_is( "5V fixed", "5.00V", "3.00A" ) && home_v( "5.00V" ) && home_i( "1.00A" ) );
	(void)take_text();
}

static void test_setvi( void )
{
	char t[VIEW_MAX + 1];
	start_5v();
	open_setvi();
	CHECK( sv_v( "5.00V", true ) && sv_i( "1.00A", false ) );
	CHECK( setvi_side( OWN_R1, "max 3.00A" ) );
	CHECK( no_redraw() );

	// One step up; no Request before 1 s, one Request after 1 s.
	int n = stub_ntx;
	key( KEY_FWD, KEV_SHORT );
	CHECK( sv_v( "5.10V", true ) );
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
	CHECK( sv_v( "5.40V", true ) );
	run( 502 ); // the Request goes in the last pass
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 4, 5400, 1000 ) );
	accept_and_ready();

	// Both keys briefly: current selected. Clamp at 1.00 A and at the
	// limit of the APDO (3.00 A at 5.40 V).
	key( KEY_BOTH, KEV_SHORT );
	CHECK( sv_v( "5.40V", false ) && sv_i( "1.00A", true ) );
	key( KEY_BACK, KEV_SHORT );
	CHECK( sv_i( "1.00A", true ) );
	keys( KEY_FWD, KEV_REPEAT, 60 );
	CHECK( sv_i( "3.00A", true ) );

	// Voltage up to 5.90 V keeps 3.00 A; the next step (APDO 5 only) cuts
	// the current to 2.75 A (D3).
	key( KEY_BOTH, KEV_SHORT );
	keys( KEY_FWD, KEV_SHORT, 5 );
	CHECK( sv_v( "5.90V", true ) && sv_i( "3.00A", false ) );
	key( KEY_FWD, KEV_SHORT );
	CHECK( sv_v( "6.00V", true ) && sv_i( "2.75A", false ) );
	// Down again: the current stays at 2.75 A.
	key( KEY_BACK, KEV_SHORT );
	CHECK( sv_v( "5.90V", true ) && sv_i( "2.75A", false ) );

	// Clamp at both ends of the range.
	keys( KEY_FWD, KEV_REPEAT, 100 );
	CHECK( sv_v( "11.00V", true ) );
	keys( KEY_BACK, KEV_REPEAT, 100 );
	view_volts( MIN_MV, t );
	CHECK( sv_v( t, true ) );
	key( KEY_BACK, KEV_SHORT );
	CHECK( sv_v( t, true ) );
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
	CHECK( on_setvi() );
	key( KEY_BOTH, KEV_LONG );
	CHECK( on_home() && state_is( "PPS OK", t, "2.75A" ) );
	CHECK( home_v( t ) && home_i( "2.75A" ) && menu_is( "Set V/I" ) );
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
	CHECK( stub_ntx == n && sv_v( "5.20V", true ) );
	accept_and_ready();
	CHECK( s_pe.active.mv == 9000 );
	panel_step( stub_now ); // commit now accepted
	step();
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 4, 5200, 1000 ) );
	accept_and_ready();
	key( KEY_BOTH, KEV_LONG );
	panel_step( stub_now );
	CHECK( state_is( "PPS OK", "5.20V", "1.00A" ) );

	// The edit stays open after the user leaves Set V/I before the commit.
	open_setvi();
	key( KEY_FWD, KEV_SHORT );
	key( KEY_BOTH, KEV_LONG );
	CHECK( on_home() && home_v( "5.30V" ) );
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
	CHECK( state_is( "REFUSED", "5.00V", "3.00A" ) && home_range( "no PPS", "" ) );
	run( 3000 );
	CHECK( state_is( "REFUSED", "5.00V", "3.00A" ) );
	CHECK( no_redraw() );
	// With no PPS range the set point does not move.
	open_setvi();
	CHECK( setvi_side( "no PPS", "" ) );
	key( KEY_FWD, KEV_SHORT );
	CHECK( sv_v( "5.00V", true ) );
	run( 2 * PANEL_COMMIT_MS );
	CHECK( stub_ntx == n );
	// New capabilities end the REFUSED text.
	key( KEY_BOTH, KEV_LONG );
	CHECK( state_is( "REFUSED", "5.00V", "3.00A" ) );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	CHECK( state_is( "5V fixed", "5.00V", "3.00A" ) && home_range( OWN_R1, "max 3.00A" ) );
	(void)take_text();
}

// A charger with a gap between two APDOs: a voltage step skips the gap.
static void test_gap( void )
{
	// Fixed 5 V, PPS 3.3-5.9 V 3.00 A, PPS 9.0-11.0 V 2.00 A.
	static const uint32_t caps[3] = { 0x0801912cu, 0xc076213cu, 0xc0dc5a28u };
	start_caps( caps, 3 );
	open_setvi();
	key( KEY_BOTH, KEV_SHORT );
	keys( KEY_FWD, KEV_SHORT, 20 ); // 2.00 A
	key( KEY_BOTH, KEV_SHORT );
	keys( KEY_FWD, KEV_SHORT, 9 );
	CHECK( sv_v( "5.90V", true ) && sv_i( "2.00A", false ) );
	key( KEY_FWD, KEV_SHORT );
	CHECK( sv_v( "9.00V", true ) && sv_i( "2.00A", false ) );
	key( KEY_BACK, KEV_SHORT );
	CHECK( sv_v( "5.90V", true ) );
	int n = stub_ntx;
	run( PANEL_COMMIT_MS + 2 );
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 2, 5900, 2000 ) );
	accept_and_ready();
	(void)take_text();
}

// The plan.md step 4b REFUSED path: the state shows the active PPS
// contract.
static void test_refused_pps( void )
{
	refused_after_pps();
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
	run_keys( KEYS_RAW_FWD, 100 ); // menu to "Set V/I"
	run_keys( 0, 100 );
	CHECK( menu_is( "Set V/I" ) );
	int n = stub_ntx;
	run_keys( KEYS_RAW_FWD, 1500 ); // long: open, then repeat ticks
	run_keys( 0, 2000 );
	CHECK( on_setvi() && sv_v( "5.00V", true ) );
	CHECK( stub_ntx == n && !s_pe.targetPending );
	// A new hold repeats; a short press steps.
	run_keys( KEYS_RAW_FWD, 1000 ); // ticks at 520, 670, 820, 970 ms
	run_keys( 0, 50 );
	CHECK( sv_v( "5.40V", true ) );
	run_keys( KEYS_RAW_BACK, 100 );
	run_keys( 0, 50 );
	CHECK( sv_v( "5.30V", true ) );
	for ( int i = 0; i < 2000 && stub_ntx == n; i++ )
		run_keys( 0, 1 );
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 4, 5300, 1000 ) );
	accept_and_ready();
	// Both keys held: home, with no step and no menu move.
	run_keys( KEYS_RAW_FWD | KEYS_RAW_BACK, 1500 );
	run_keys( KEYS_RAW_BACK, 500 );
	run_keys( 0, 50 );
	CHECK( on_home() && home_v( "5.30V" ) && menu_is( "Set V/I" ) );
	run_keys( 0, 2 * PANEL_COMMIT_MS );
	CHECK( stub_ntx == n + 1 );
	// Scan: open with a long fwd, home with a long back; no menu move.
	run_keys( KEYS_RAW_BACK, 100 );
	run_keys( 0, 100 );
	CHECK( menu_is( "Scan charger" ) );
	run_keys( KEYS_RAW_FWD, 1500 );
	run_keys( 0, 100 );
	CHECK( on_scan() );
	run_keys( KEYS_RAW_BACK, 1500 );
	run_keys( 0, 100 );
	// Home (the PD side is not checked here: no source answers).
	CHECK( on_home() && menu_is( "Scan charger" ) && s_raw == 0 );
	(void)take_text();
}

static void test_scan( void )
{
	// Scan: "scanning", then the PDO rows; the set point goes again.
	start_5v();
	key( KEY_FWD, KEV_LONG ); // menu on "Scan charger"
	CHECK( on_scan() && scan_msg_is( "scanning" ) );
	int n = stub_ntx;
	pass();
	CHECK( stub_ntx == n + 1 && pd_is_ctrl( last_tx()->header, PD_CTRL_GET_SOURCE_CAP ) );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	pass();
	CHECK( last_tx()->obj[0] == 0x1104B12Cu );
	CHECK( scan_list_is( OWN_ROWS, 5, 0 ) );
	accept_and_ready();
	run( 100 );
	CHECK( stub_ntx == n + 2 ); // no second scan
	CHECK( no_redraw() );
	// 5 rows: the short keys do nothing.
	key( KEY_FWD, KEV_SHORT );
	key( KEY_BACK, KEV_SHORT );
	CHECK( scan_list_is( OWN_ROWS, 5, 0 ) );
	// Long fwd and repeat do nothing; long back: home.
	key( KEY_FWD, KEV_LONG );
	key( KEY_FWD, KEV_REPEAT );
	CHECK( scan_list_is( OWN_ROWS, 5, 0 ) && stub_ntx == n + 2 );
	key( KEY_BACK, KEV_LONG );
	CHECK( on_home() && state_is( "5V fixed", "5.00V", "3.00A" ) && home_v( "5.00V" ) );

	// No answer: timeout.
	key( KEY_FWD, KEV_LONG );
	pass();
	run( T_SENDER_RESPONSE_MS + 2 );
	CHECK( s_pe.state == PE_READY && scan_msg_is( "no answer" ) );
	// Not_Supported.
	key( KEY_BACK, KEV_LONG );
	key( KEY_FWD, KEV_LONG );
	pass();
	stub_rx_ctrl( PD_CTRL_NOT_SUPPORTED );
	pass();
	CHECK( scan_msg_is( "not supported" ) );
	key( KEY_BACK, KEV_LONG );

	// BUSY: the scan goes when the negotiation ends.
	console_exec( "set 9 1.5" );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	n = stub_ntx;
	key( KEY_FWD, KEV_LONG );
	panel_step( stub_now );
	CHECK( scan_msg_is( "scanning" ) && stub_ntx == n && !s_pe.srcCapDue );
	accept_and_ready();
	panel_step( stub_now );
	CHECK( s_pe.srcCapDue );
	pass();
	CHECK( stub_ntx == n + 1 && pd_is_ctrl( last_tx()->header, PD_CTRL_GET_SOURCE_CAP ) );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	pass();
	CHECK( last_tx()->obj[0] == 0x5103841Eu ); // the PPS set point again
	CHECK( scan_list_is( OWN_ROWS, 5, 0 ) );

	// No caps yet: "waiting".
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0 );
	panel_init( stub_now );
	pass();
	CHECK( state_is( "waiting", "", "" ) && home_range( "no PPS", "" ) );
	key( KEY_FWD, KEV_LONG );
	CHECK( scan_msg_is( "waiting" ) );
	// The scan goes when the capabilities have come.
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	int m = stub_ntx;
	pass();
	pass();
	CHECK( stub_ntx == m + 1 && pd_is_ctrl( last_tx()->header, PD_CTRL_GET_SOURCE_CAP ) );
	CHECK( scan_msg_is( "scanning" ) );
	(void)take_text();
}

// Scan list with 7 rows (D30): scroll one row per short press, stop at the
// ends, start at the top on each open, clamp on new capabilities.
static void test_scan_scroll( void )
{
	g_scan_full();
	CHECK( scan_list_is( FULL_ROWS, 7, 0 ) );
	key( KEY_BACK, KEV_SHORT ); // at the top: nothing
	CHECK( scan_list_is( FULL_ROWS, 7, 0 ) );
	key( KEY_FWD, KEV_SHORT );
	CHECK( scan_list_is( FULL_ROWS, 7, 1 ) );
	key( KEY_FWD, KEV_SHORT );
	CHECK( scan_list_is( FULL_ROWS, 7, 2 ) );
	key( KEY_FWD, KEV_SHORT ); // at the end: nothing
	CHECK( scan_list_is( FULL_ROWS, 7, 2 ) );
	CHECK( no_redraw() );
	keys( KEY_BACK, KEV_REPEAT, 3 ); // repeat does nothing
	CHECK( scan_list_is( FULL_ROWS, 7, 2 ) );
	key( KEY_BACK, KEV_SHORT );
	CHECK( scan_list_is( FULL_ROWS, 7, 1 ) );
	key( KEY_FWD, KEV_SHORT );

	// New capabilities with 6 rows while the list shows: clamp to row 1.
	give_caps( FULL_PDO, 6, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	CHECK( scan_list_is( FULL_ROWS, 6, 1 ) );
	// With 5 rows: no scroll bar, row 0.
	give_caps( FULL_PDO, 5, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	CHECK( scan_list_is( FULL_ROWS, 5, 0 ) );

	// A new open starts at the top.
	give_caps( FULL_PDO, 7, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	keys( KEY_FWD, KEV_SHORT, 2 );
	CHECK( scan_list_is( FULL_ROWS, 7, 2 ) );
	key( KEY_BACK, KEV_LONG );
	key( KEY_FWD, KEV_LONG );
	pass();
	give_caps( FULL_PDO, 7, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	CHECK( scan_list_is( FULL_ROWS, 7, 0 ) );
	(void)take_text();
}

int main( void )
{
	test_view();
	test_golden_files();
	test_goldens();
	test_home_menu();
	test_setvi();
	test_setvi_commit();
	test_gap();
	test_refused_pps();
	test_refused_then_edit();
	test_keys_to_panel();
	test_scan();
	test_scan_scroll();
	return test_summary();
}
