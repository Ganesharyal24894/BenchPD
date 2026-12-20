// Host tests for src/app/panel and src/app/view with the PHY stub.
//
// - Golden frames (control panel D29): the full 128x64 frame of each
//   screen state is equal to the frame that the canvas renderer drew
//   (test/golden/*.pbm, see test/golden/SOURCE.txt).
// - Splash: the finished badge is not home. Home follows PANEL_SPLASH_MS.
//   Developer Mode follows the knob flag. A key in the splash opens nothing.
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
#include "app/settings.h"
#include "fakes/fake_flash.h"
#include "app/keys.h"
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

// One main loop pass as in main.c: PD, then the panel, then the flash
// step (no flash port unless a test gives one).
static void pass( void )
{
	step();
	panel_step( stub_now );
	settings_step( stub_now );
}

// A PPS keep-alive is answered at once and is not kept in the stub_tx
// record, so the tests count only the other messages.
static void answer_keepalive( void )
{
	if ( s_pe.state == PE_WAIT_ACCEPT && s_pe.reqReason == REQ_KEEPALIVE )
	{
		stub_ntx--;
		stub_rx_ctrl( PD_CTRL_ACCEPT );
		step();
		stub_rx_ctrl( PD_CTRL_PS_RDY );
		step();
	}
}

// Passes for ms, one per ms.
static void run( uint32_t ms )
{
	for ( uint32_t i = 0; i < ms; i++ )
	{
		pass();
		answer_keepalive();
		stub_now++;
	}
}

static void event( uint8_t kind, int steps )
{
	key_ev_t ev = { kind, (int16_t)steps };
	panel_key( &ev, stub_now );
	panel_step( stub_now );
}

// One event with all steps (a fast turn), > 0 = right.
static void turn( int steps )
{
	event( KEV_TURN, steps );
}

// n single clicks, > 0 = right.
static void clicks( int n )
{
	for ( ; n > 0; n-- )
		turn( 1 );
	for ( ; n < 0; n++ )
		turn( -1 );
}

static void press( void )
{
	event( KEV_SHORT, 0 );
}

static void hold( void )
{
	event( KEV_LONG, 0 );
}

static void holds( int n )
{
	for ( int i = 0; i < n; i++ )
		hold();
}

// The knob and the switch for keys_step() (run_keys(), drive()).
#define UP   false
#define DOWN true
static uint16_t s_count;

static void keys_start( void )
{
	keys_init( UP, s_count, stub_now );
}

// Move the raw counter by n clicks, > 0 = right; the next pass sees it.
static void knob( int n )
{
	s_count = (uint16_t)( s_count + n * KEYS_KNOB_DIR * KEYS_KNOB_COUNTS );
}

// Past the splash, so the next panel_step draws home. The knob flag is false.
static void panel_begin( void )
{
	panel_init( stub_now - PANEL_SPLASH_MS, false );
}

// Attach and a 5 V contract with caps (n PDOs). The panel is not started.
static void attach_caps( const uint32_t *pdo, uint8_t n )
{
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0 );
	console_init();
	settings_init( 0 );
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
}

// Attach, then home (the splash is already over).
static void start_caps( const uint32_t *pdo, uint8_t n )
{
	attach_caps( pdo, n );
	panel_begin();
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

// The full-screen home (D58): the rule at y 31 in place of y 27.
static bool is_full( void )
{
	return gfx_get( panel_gfx(), 100, 31 ) && !gfx_get( panel_gfx(), 100, 27 );
}

// Home: V (7-seg at 2, 0) and I (7-seg at 2, 27); full home: 11x27 at
// (2, 1) and (2, 36).
static bool home_v( const char *t )
{
	gfx_init( &s_want );
	if ( is_full() )
	{
		gfx_seg7_h( &s_want, 2, 1, t, true, GFX_SEG7_H27 );
		return said( box_eq( 0, 0, 72, 31 ), "full home V", t, 0 );
	}
	gfx_seg7( &s_want, 2, 0, t, true );
	return said( box_eq( 0, 0, 72, 22 ), "home V", t, 0 );
}

static bool home_i( const char *t )
{
	gfx_init( &s_want );
	if ( is_full() )
	{
		gfx_seg7_h( &s_want, 2, 36, t, true, GFX_SEG7_H27 );
		return said( box_eq( 0, 31, 72, 64 ), "full home I", t, 0 );
	}
	gfx_seg7( &s_want, 2, 27, t, true );
	return said( box_eq( 0, 22, 72, 49 ), "home I", t, 0 );
}

// The M tag (D56) on home: H4 at (61, 28), full home at (61, 39); CL:
// x 58.
static bool m_tag( void )
{
	return gfx_get( panel_gfx(), 65, is_full() ? 41 : 30 ) && !gfx_get( panel_gfx(), 59, is_full() ? 41 : 30 );
}
static bool cl_tag( void )
{
	return gfx_get( panel_gfx(), 59, is_full() ? 41 : 30 );
}

// Home right column: status word (74, 0), contract voltage (74, 9) and
// current (74, 18); full home: y 2, 11, 20.
static bool state_is( const char *st, const char *cv, const char *ci )
{
	gfx_init( &s_want );
	int y = is_full() ? 2 : 0;
	gfx_text( &s_want, 74, (uint8_t)y, st, true );
	gfx_text( &s_want, 74, (uint8_t)( y + 9 ), cv, true );
	gfx_text( &s_want, 74, (uint8_t)( y + 18 ), ci, true );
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

// Set V/I (model A, render.c setvi_a()): value row k (0 = V at y 1, 1 = I
// at y 24) with the pointer (focus, list mode) or the rounded box (focus,
// edit mode).
static bool sv_row( uint8_t k, const char *t, bool focus, bool edit )
{
	uint8_t y = k ? 24 : 1;
	gfx_init( &s_want );
	bool boxed = focus && edit;
	if ( boxed )
		gfx_fill_round( &s_want, 4, (uint8_t)( y - 1 ), (uint8_t)( gfx_seg7_w( t ) - 2 + 4 ), 23 );
	else if ( focus )
		gfx_pointer( &s_want, 0, (uint8_t)( y + 10 ) );
	gfx_seg7( &s_want, 6, y, t, !boxed );
	return said( box_eq( 0, y - 1, 79, y + 22 ), k ? "Set V/I I" : "Set V/I V", t,
		boxed ? "edit" : focus ? "pointer" : 0 );
}
#define sv_v( t, f, e ) sv_row( 0, t, f, e )
#define sv_i( t, f, e ) sv_row( 1, t, f, e )

// Set V/I title and the range line on the bottom row. No save hint.
static bool sv_side( const char *line, bool edit )
{
	(void)edit;
	gfx_init( &s_want );
	gfx_text( &s_want, 80, 8, "Set V/I", true );
	gfx_text( &s_want, centre_ink( line ), 56, line, true );
	bool ok = box_eq( 79, 0, 128, 23 ) && box_eq( 0, 46, 128, 64 );
	return said( ok, "Set V/I title and range line", line, 0 );
}

static void draw_heading( const char *t )
{
	gfx_init( &s_want );
	gfx_fill_round( &s_want, 0, 0, 128, 10 );
	gfx_text( &s_want, centre_ink( t ), 1, t, false );
}

// The same list geometry as panel.c.
#define T_LIST_N 4
#define T_LIST_Y0 12
#define T_LIST_RH 8
#define T_LIST_PITCH 14
#define T_LIST_X 6
#define T_THUMB_X 125

static uint8_t t_list_y( int i )
{
	return (uint8_t)( T_LIST_Y0 + i * T_LIST_PITCH );
}

static void t_text_fit( uint8_t x, uint8_t y, const char *s, uint8_t maxX )
{
	char b[28];
	uint8_t n = 0;
	uint8_t cx = x;
	while ( s[n] && n + 1u < sizeof b )
	{
		if ( (uint16_t)cx + 6u > maxX )
			break;
		b[n] = s[n];
		n++;
		cx = (uint8_t)( cx + 6u );
	}
	b[n] = 0;
	if ( n )
		gfx_text( &s_want, x, y, b, true );
}

static uint8_t t_val_x( const char *val, uint8_t maxX )
{
	uint8_t iw = (uint8_t)( gfx_text_w( val ) - 1u );
	uint8_t end = (uint8_t)( maxX - 3u );
	return (uint8_t)( end - iw + 1u );
}

static void t_row_text( uint8_t y, const char *s, bool focus, uint8_t maxX )
{
	t_text_fit( T_LIST_X, y, s, maxX );
	if ( focus )
		gfx_pointer( &s_want, 0, (uint8_t)( y + 3 ) );
}

static void t_row_pair( uint8_t y, const char *lab, const char *val, bool focus, bool edit, uint8_t maxX )
{
	uint8_t vx = t_val_x( val, maxX );
	t_text_fit( T_LIST_X, y, lab, vx );
	if ( focus )
		gfx_pointer( &s_want, 0, (uint8_t)( y + 3 ) );
	if ( edit )
	{
		uint8_t iw = (uint8_t)( gfx_text_w( val ) - 1u );
		gfx_fill_round( &s_want, (uint8_t)( vx - 2u ), (uint8_t)( y - 1u ), (uint8_t)( iw + 4u ), 10 );
		gfx_text( &s_want, vx, y, val, false );
	}
	else
		gfx_text( &s_want, vx, y, val, true );
}

static void t_thumb( int n, int first, int vis )
{
	if ( vis == 0 || vis >= n )
		return;
	const int track = T_LIST_PITCH * ( T_LIST_N - 1 ) + T_LIST_RH;
	for ( int y = 0; y < track; y += 2 )
		gfx_fill( &s_want, 126, (uint8_t)( T_LIST_Y0 + y ), 1, 1, true );
	int th = track * vis / n;
	if ( th < 6 )
		th = 6;
	gfx_fill( &s_want, T_THUMB_X, (uint8_t)( T_LIST_Y0 + ( track - th ) * first / ( n - vis ) ), 3, (uint8_t)th,
		true );
}

// Limits screen: 3 rows, an arrow on the focus, a thumb. The charger
// reference line is not drawn. Edit puts a white box on the value.
static bool limits_is( const char *sw, const char *minv, const char *maxv, const char *maxi, int focus, bool edit,
	const char *ref )
{
	(void)ref;
	draw_heading( "Limits" );
	const char *lab[4] = { "Limits", "min V", "max V", "max I" };
	const char *val[4] = { sw, minv, maxv, maxi };
	int first = focus > T_LIST_N - 1 ? focus - ( T_LIST_N - 1 ) : 0;
	int vis = 0;
	for ( int i = 0; i < T_LIST_N && first + i < 4; i++ )
	{
		int k = first + i;
		t_row_pair( t_list_y( i ), lab[k], val[k], k == focus, k == focus && edit, T_THUMB_X );
		vis++;
	}
	t_thumb( 4, first, vis );
	char what[64];
	snprintf( what, sizeof( what ), "%s %s %s %s focus %d%s", sw, minv, maxv, maxi, focus, edit ? " edit" : "" );
	return said( box_eq( 0, 0, 128, 64 ), "Limits", what, 0 );
}

// Scan screen with a status text.
static bool scan_msg_is( const char *t )
{
	draw_heading( "Scan charger" );
	gfx_text( &s_want, centre_ink( t ), 33, t, true );
	return said( box_eq( 0, 0, 128, 64 ), "scan status", t, 0 );
}

// Scan list: 3 rows, an arrow on the focus, a thumb when n > 3.
static bool scan_list_is( const char *const *rows, int n, int focus, int first )
{
	draw_heading( "Scan charger" );
	uint8_t maxX = n > T_LIST_N ? T_THUMB_X : GFX_W;
	int vis = 0;
	for ( int i = 0; i < T_LIST_N && first + i < n; i++ )
	{
		t_row_text( t_list_y( i ), rows[first + i], first + i == focus, maxX );
		vis++;
	}
	t_thumb( n, first, vis );
	char what[32];
	snprintf( what, sizeof( what ), "focus %d first %d", focus, first );
	return said( box_eq( 0, 0, 128, 64 ), "scan list", what, 0 );
}

// The scan note: light message, "ok" dark in a white box.
static void want_ok( void )
{
	const char *ok = "ok";
	uint8_t bw = (uint8_t)( gfx_text_w( ok ) - 1u + 10u );
	uint8_t x = (uint8_t)( ( 128u - bw ) / 2u );
	gfx_fill_round( &s_want, x, 46, bw, 14 );
	gfx_text( &s_want, (uint8_t)( x + 5u ), 49, ok, false );
}

static bool scan_pop_is( const char *l1, const char *l2 )
{
	draw_heading( "Scan charger" );
	if ( l1 && l1[0] )
	{
		gfx_text( &s_want, centre_ink( l1 ), 14, l1, true );
		gfx_text( &s_want, centre_ink( l2 ), 26, l2, true );
	}
	else if ( l2 && l2[0] )
		gfx_text( &s_want, centre_ink( l2 ), 22, l2, true );
	want_ok();
	return said( box_eq( 0, 0, 128, 64 ), "scan note", l2, 0 );
}

// The screen now: home (rule at y 27), Set V/I (title), Limits and scan
// (heading).
static bool on_home( void )
{
	return ( gfx_get( panel_gfx(), 100, 27 ) || is_full() ) && !gfx_get( panel_gfx(), 64, 0 );
}

static bool on_setvi( void )
{
	gfx_init( &s_want );
	gfx_text( &s_want, 80, 8, "Set V/I", true );
	return box_eq( 79, 0, 128, 23 );
}

static bool on_heading( const char *t )
{
	draw_heading( t );
	return box_eq( 0, 0, 128, 10 );
}
#define on_scan() on_heading( "Scan charger" )
#define on_limits() on_heading( "Limits" )

// Home menu: turn right to the item, then press.
static void open_item( const char *label )
{
	if ( is_full() )
		press(); // only shows the menu row (D58)
	for ( int i = 0; i < 8; i++ )
	{
		gfx_init( &s_want );
		char row[32];
		snprintf( row, sizeof( row ), "< %s >", label );
		gfx_text( &s_want, centre_adv( row ), 56, row, true );
		if ( box_eq( 0, 49, 128, 64 ) )
		{
			press();
			return;
		}
		clicks( 1 );
	}
	CHECK( !"menu item not found" );
}
#define open_setvi() open_item( "Set V/I" )
#define open_limits() open_item( "Limits" )

// No change: no chunk is drawn again.
static bool no_redraw( void )
{
	panel_gfx()->dirty = 0;
	run( 50 );
	return panel_gfx()->dirty == 0;
}

// Wait for the 3 s save of an edit and one more pass, so a Request of
// the save goes out.
static void save( void )
{
	run( PANEL_SAVE_MS + 2 );
}

// User limits from the shell.
static void shell_limits( const char *values, bool on )
{
	char cmd[48];
	snprintf( cmd, sizeof( cmd ), "limit %s", values );
	console_exec( cmd );
	console_exec( on ? "limit on" : "limit off" );
	pass();
	if ( s_pe.state == PE_WAIT_ACCEPT )
		accept_and_ready();
	panel_step( stub_now );
	(void)take_text();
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
	pe_t fx = s_pe;
	fx.active.mv = 9000;
	view_contract( &fx, PE_REQ_OK, a, b, c );
	CHECK( strcmp( a, "9V fixed" ) == 0 );
	fx.active.mv = 12000;
	view_contract( &fx, PE_REQ_OK, a, b, c );
	CHECK( strcmp( a, "12V fixed" ) == 0 );
	fx.active.mv = 5500;
	view_contract( &fx, PE_REQ_OK, a, b, c );
	CHECK( strcmp( a, "5.5V fixed" ) == 0 );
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

// Step 4c view texts (D47): 19 characters are not cut.
static void test_view_4c( void )
{
	char t[VIEW_MAX + 1];
	pps_range_t r;
	pd_pps_range( BENCH_PDO, 5, &r );
	view_range_line( &r, t );
	CHECK( strcmp( t, PPS_V_FLOOR_MV == 4000u ? "4.0-11.0V max 3.00A" : "3.3-11.0V max 3.00A" ) == 0 );
	CHECK( strlen( t ) == 19 );
	pd_pps_range( BENCH_PDO, 3, &r );
	view_range_line( &r, t );
	CHECK( strcmp( t, "no PPS" ) == 0 );
	view_charger_line( BENCH_PDO, 5, t );
	CHECK( strcmp( t, "PPS 3.3-11.0V 3.00A" ) == 0 );
	view_charger_line( FULL_PDO, 7, t );
	CHECK( strcmp( t, "PPS 3.3-21.0V 5.00A" ) == 0 && strlen( t ) == 19 );
	view_charger_line( BENCH_PDO, 3, t );
	CHECK( strcmp( t, "no PPS" ) == 0 );
	pps_user_t u = { true, 4000, 12000, 2000 };
	pd_pps_eff_range( BENCH_PDO, 5, &u, &r );
	view_range_line( &r, t );
	CHECK( strcmp( t, "4.0-11.0V max 2.00A" ) == 0 );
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
	clicks( 1 ); // menu on "Set V/I"
}

static void g_h4_scan( void )
{
	g_own_9v();
}

static void g_h4_limits( void )
{
	g_own_9v();
	clicks( 2 ); // menu on "Limits"
}

static void g_sa_list_v( void )
{
	g_own_9v();
	open_setvi();
}

static void g_sa_list_i( void )
{
	g_sa_list_v();
	clicks( 1 );
}

static void g_sa_edit_v( void )
{
	g_sa_list_v();
	press();
}

static void g_sa_edit_i( void )
{
	g_sa_list_i();
	press();
}

static void g_sa_start( void )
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

static void g_sa_worst( void )
{
	g_full_21v();
	open_setvi();
}

static void g_sa_edit21( void )
{
	g_sa_worst();
	press();
}

static void g_home_worst( void )
{
	g_full_21v();
	clicks( 1 );
}

static void g_home_fixed( void )
{
	start_5v();
	clicks( 1 );
}

static void g_home_waiting( void )
{
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0 );
	panel_begin();
	pass();
	clicks( 1 );
	CHECK( s_pe.npdo == 0 );
}

// REFUSED at fixed 5 V (D18 normal case): on the 7-PDO charger at fixed
// 5 V, edit V to 15.00 V; before the save the owner charger caps come
// (fixed 5 V again); the save gives PE_REQ_REFUSED. The digits follow the
// target: the D2 start value. Then home.
static void g_home_refused( void )
{
	start_caps( FULL_PDO, 7 );
	open_setvi();
	press();
	clicks( 100 );
	CHECK( sv_v( "15.00V", true, true ) );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	int n = stub_ntx;
	save();
	CHECK( stub_ntx == n && s_pe.active.kind == CT_FIXED );
	hold();
	(void)take_text();
}

// REFUSED with a PPS contract (plan step 4b): PPS 9.00 V 1.50 A on the
// 7-PDO charger; edit V to 15.00 V; before the save the owner charger caps
// come and the policy requests 9.00 V 1.50 A again; the save gives
// PE_REQ_REFUSED. The state block shows the active PPS contract.
static void g_home_refused_pps( void )
{
	start_caps( FULL_PDO, 7 );
	shell_set( "set 9 1.5" );
	open_setvi();
	press();
	clicks( 60 );
	CHECK( sv_v( "15.00V", true, true ) );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	pass();
	CHECK( last_tx()->obj[0] == 0x5103841Eu ); // 9.00 V 1.50 A on APDO 5
	accept_and_ready();
	int n = stub_ntx;
	save();
	CHECK( stub_ntx == n && s_pe.active.mv == 9000 && s_pe.target.mv == 9000 );
	hold();
	CHECK( state_is( "REFUSED", "9.00V", "1.50A" ) && home_v( "9.00V" ) && home_i( "1.50A" ) );
	(void)take_text();
}

// Pending: active 9.00 V, the saved 10.00 V Request sent, no PS_RDY yet.
static void g_home_pending( void )
{
	g_own_9v();
	open_setvi();
	press();
	clicks( 10 );
	int n = stub_ntx;
	for ( int i = 0; i < 2 * (int)PANEL_SAVE_MS && stub_ntx == n; i++ )
		run( 1 );
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 5, 10000, 1500 ) );
	CHECK( s_pe.state == PE_WAIT_ACCEPT && s_pe.targetPending && s_pe.active.mv == 9000 );
	hold();
}

static void g_sa_nopps( void )
{
	start_caps( BENCH_PDO, 3 );
	open_setvi();
}

// Limits on 4.00 V - 12.00 V, max 2.00 A, PPS 9.00 V 1.50 A (inside).
static void g_limited( void )
{
	g_own_9v();
	shell_limits( "4 12 2", true );
	CHECK( s_pe.user.on && s_pe.active.mv == 9000 && !s_pe.targetPending );
}

static void g_home_limited( void )
{
	g_limited();
	clicks( 1 );
}

static void g_sa_limited( void )
{
	g_limited();
	open_setvi();
}

// D38: min V above the charger maximum: fixed 5 V, range "no PPS", tag.
static void g_home_limited_empty( void )
{
	start_5v();
	shell_limits( "12 21 5", true );
	clicks( 2 );
	CHECK( s_pe.active.kind == CT_FIXED );
}

static void g_la( bool on, int focus, bool edit )
{
	start_5v();
	shell_limits( "4 12 2", on );
	open_limits();
	clicks( focus );
	if ( edit )
		press();
}
static void g_la_on( void ) { g_la( true, 0, false ); }
static void g_la_off( void ) { g_la( false, 0, false ); }
static void g_la_list_minv( void ) { g_la( true, 1, false ); }
static void g_la_list_maxv( void ) { g_la( true, 2, false ); }
static void g_la_list_maxi( void ) { g_la( true, 3, false ); }
static void g_la_edit_maxv( void ) { g_la( true, 2, true ); }
static void g_la_edit_maxi( void ) { g_la( true, 3, true ); }

static void g_la_nopps( void )
{
	start_caps( BENCH_PDO, 3 );
	shell_limits( "4 12 2", true );
	open_limits();
}

static void g_scanning( void )
{
	start_5v();
	press();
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
	press();
	pass();
	give_caps( FULL_PDO, 7, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	panel_step( stub_now );
}

// One click left on row 1: the focus wraps to row 7 (rows 5-7 show).
static void g_scan_full_end( void )
{
	g_scan_full();
	clicks( -1 );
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
	panel_begin();
	pass();
	press();
}

// ---------------------------------------------------------------- 4d scenarios

// Source PPS_Status (D54): Extended, NDO 2, Source/DFP, rev 3.x.
static void give_pps_status( uint32_t o0, uint32_t o1 )
{
	uint32_t o[2] = { o0, o1 };
	stub_rx( (uint16_t)( 0x8000u | ( 2u << 12 ) | ( 6u << 9 ) | 0x01a0u | PD_EXT_PPS_STATUS ), 2, o );
}
#define ST_BENCH 0xffff8004u, 0x000000ffu  // V FFFFh, I FFh, flags 0 (owner charger)
#define ST_894   0x01bf8004u, 0x0000001au  // 8.94 V, 1.30 A, CV
#define ST_894CL 0x01bf8004u, 0x0000081au  // 8.94 V, 1.30 A, CL
#define ST_610CL 0x01318004u, 0x0000081eu  // 6.10 V, 1.50 A, CL
#define ST_VONLY 0x01bf8004u, 0x000000ffu  // 8.94 V, I not given

// The open check goes out in the next pass; the source answers.
static void answer_check( uint32_t o0, uint32_t o1 )
{
	pass();
	CHECK( s_pe.state == PE_WAIT_PPS_ST );
	stub_now += 14;
	give_pps_status( o0, o1 );
	pass();
	CHECK( s_pe.state == PE_READY );
}

// Home with "Show on home" on and one answer; menu on "Set V/I".
static void g_rb_home( uint32_t o0, uint32_t o1 )
{
	console_exec( "readback on" );
	answer_check( o0, o1 );
	clicks( 1 ); // menu on "Set V/I"
	(void)take_text();
}

static void g_h4_presets( void )
{
	g_own_9v();
	clicks( 3 ); // menu on "Presets"
}

static void g_h4_readback( void )
{
	g_own_9v();
	clicks( 4 ); // menu on "Readback"
}

static void g_home_rb( void )
{
	g_own_9v();
	g_rb_home( ST_894 );
}

static void g_home_rb_cl( void )
{
	g_own_9v();
	g_rb_home( ST_610CL );
}

static void g_home_rb_lim( void )
{
	g_limited();
	g_rb_home( ST_894 );
}

static void g_home_rb_cl_lim( void )
{
	g_limited();
	g_rb_home( ST_610CL );
}

// Presets list at PPS 9.00 V 1.50 A, focus on slot k (1-10).
static void g_pre_at( int k )
{
	g_own_9v();
	open_item( "Presets" );
	if ( k > 5 )
		clicks( -( 11 - k ) ); // up from slot 1 (wrap)
	else
		clicks( k - 1 );
}
static void g_pre_list( void ) { g_pre_at( 3 ); }
static void g_pre_na( void ) { g_pre_at( 4 ); }
static void g_pre_scrolled( void ) { g_pre_at( 8 ); }

static void g_pre_actions( void )
{
	g_pre_at( 3 );
	press();
}

static void g_pre_actions_save( void )
{
	g_pre_actions();
	clicks( 1 );
}

static void g_pre_act_empty( void )
{
	g_pre_at( 5 );
	press();
}

// Use on slot 4 (12.00 V): refused, the text in the bottom line.
static void g_pre_act_na( void )
{
	g_pre_at( 4 );
	press();
	int n = stub_ntx;
	press();
	pass();
	CHECK( stub_ntx == n && !s_pe.targetPending );
}

// Limits 4-12 V on: Use on slot 1 (3.30 V) is outside the user limits.
static void g_pre_refused_lim( void )
{
	g_limited();
	open_item( "Presets" );
	press();
	int n = stub_ntx;
	press();
	pass();
	CHECK( stub_ntx == n && !s_pe.targetPending );
}

static void g_pre_act_fixed( void )
{
	start_5v();
	open_item( "Presets" );
	clicks( 2 );
	press();
}

// Readback menu at PPS 9.00 V 1.50 A.
static void g_rbm_open( void )
{
	g_own_9v();
	open_item( "Readback" );
}
static void g_rbm_off( void ) { g_rbm_open(); }

static void g_rbm_checking( void )
{
	g_rbm_open(); // the open already starts one check
	clicks( 1 );  // Check
	CHECK( s_pe.ppsStDue );
}

static void g_rbm_result( uint32_t o0, uint32_t o1 )
{
	g_rbm_checking();
	answer_check( o0, o1 );
}
static void g_rbm_none( void ) { g_rbm_result( ST_BENCH ); }
static void g_rbm_vonly( void ) { g_rbm_result( ST_VONLY ); }

static void g_rbm_full( void )
{
	g_own_9v();
	ctl_set_readback_show( true );
	open_item( "Readback" ); // one check, the switch already on
	answer_check( ST_894CL );
	clicks( 1 ); // Check
	CHECK( ctl_readback_show() );
}

static void g_rbm_nopps( void )
{
	start_5v();
	open_item( "Readback" );
	clicks( 1 );
	press();
}

static void g_rbm_notsup( void )
{
	g_rbm_checking();
	pass();
	stub_rx_ctrl( PD_CTRL_NOT_SUPPORTED );
	pass();
}

static void g_rbm_noanswer( void )
{
	g_rbm_checking();
	pass();
	for ( int i = 0; i <= (int)T_SENDER_RESPONSE_MS; i++ )
	{
		stub_now++;
		pass();
	}
	CHECK( s_pe.ppsStResult == PST_TIMEOUT );
}

#define STM_BENCH  0 // V FFFFh, I FFh (owner charger)
#define STM_DATA   1 // 8.94 V, 1.30 A, CV
#define STM_CL     2 // 8.94 V, 1.30 A, CL
#define STM_NOTSUP 3 // Not_Supported
#define STM_MUTE   4 // no answer
#define STM_VONLY  5
#define STM_IONLY  6
#define STM_610CL  7 // 6.10 V, 1.50 A, CL
static int s_stMode;
static int s_nChk;            // Get_PPS_Status count
static uint32_t s_chkMs[128]; // their times
static void drive( bool down, uint32_t ms );

// Full-screen home (D58): no turn or press for PANEL_ROW_MS on home; the source
// answers Requests and PPS status checks (s_stMode).
static void hide( void )
{
	keys_start();
	drive( UP, PANEL_ROW_MS + 1 ); // the row hides at 5000 ms
}
static void gf_ok( void ) { g_own_9v(); hide(); }
static void gf_worst( void ) { g_full_21v(); hide(); }
static void gf_fixed( void ) { start_5v(); hide(); }
static void gf_refused( void ) { g_home_refused(); hide(); }
static void gf_refused_pps( void ) { g_home_refused_pps(); hide(); }
static void gf_limited( void ) { g_limited(); hide(); }
static void gf_waiting( void ) { g_home_waiting(); hide(); }
static void gf_limited_empty( void ) { g_home_limited_empty(); hide(); }
// Pending: Rp = SinkTxNG, so the 10.00 V Request waits.
static void gf_pending( void )
{
	g_own_9v();
	stub_txOk = false;
	console_exec( "set 10 1.5" );
	hide();
	CHECK( s_pe.targetPending && s_pe.active.mv == 9000 );
	stub_txOk = true;
	(void)take_text();
}
static void gf_rb_at( int mode )
{
	s_stMode = mode;
	console_exec( "readback on" );
	hide();
	(void)take_text();
}
static void gf_rb( void ) { g_own_9v(); gf_rb_at( STM_DATA ); }
static void gf_rb_cl( void ) { g_own_9v(); gf_rb_at( STM_610CL ); }
static void gf_rb_lim( void ) { g_limited(); gf_rb_at( STM_DATA ); }
static void gf_rb_cl_lim( void ) { g_limited(); gf_rb_at( STM_610CL ); }

typedef struct
{
	const char *id;
	uint8_t floor; // FL_*
	void ( *setup )( void );
} golden_t;

// All frames in test/golden/ (test_golden_files() checks the folder).
static const golden_t s_golden[] = {
	// Home (H4) with the floor range: canvas frames and floor 0 twins.
	{ "home-h4-side-state-one-row", FL_4000, g_h4_side },
	{ "home-h4-side-state-one-row-f0", FL_0, g_h4_side },
	{ "home-h4-cursor-scan", FL_4000, g_h4_scan },
	{ "home-h4-cursor-scan-f0", FL_0, g_h4_scan },
	{ "home-h4-cursor-limits", FL_4000, g_h4_limits },
	{ "home-h4-cursor-limits-f0", FL_0, g_h4_limits },
	{ "home-h4-5v-fixed", FL_4000, g_home_fixed },
	{ "home-h4-5v-fixed-f0", FL_0, g_home_fixed },
	{ "home-h4-refused", FL_4000, g_home_refused },
	{ "home-h4-refused-f0", FL_0, g_home_refused },
	{ "home-h4-refused-pps", FL_4000, g_home_refused_pps },
	{ "home-h4-refused-pps-f0", FL_0, g_home_refused_pps },
	{ "home-h4-pending", FL_4000, g_home_pending },
	{ "home-h4-pending-f0", FL_0, g_home_pending },
	{ "home-h4-worst-21v", FL_4000, g_home_worst },
	{ "home-h4-worst-21v-f0", FL_0, g_home_worst },
	// Set V/I, model A.
	{ "setvi-a-list-v", FL_4000, g_sa_list_v },
	{ "setvi-a-list-v-f0", FL_0, g_sa_list_v },
	{ "setvi-a-list-i", FL_4000, g_sa_list_i },
	{ "setvi-a-list-i-f0", FL_0, g_sa_list_i },
	{ "setvi-a-edit-v", FL_4000, g_sa_edit_v },
	{ "setvi-a-edit-v-f0", FL_0, g_sa_edit_v },
	{ "setvi-a-edit-i", FL_4000, g_sa_edit_i },
	{ "setvi-a-edit-i-f0", FL_0, g_sa_edit_i },
	{ "setvi-a-start-5v", FL_4000, g_sa_start },
	{ "setvi-a-start-5v-f0", FL_0, g_sa_start },
	{ "setvi-a-worst-21v", FL_4000, g_sa_worst },
	{ "setvi-a-worst-21v-f0", FL_0, g_sa_worst },
	{ "setvi-a-edit-21v", FL_4000, g_sa_edit21 },
	{ "setvi-a-edit-21v-f0", FL_0, g_sa_edit21 },
	// Both floors (no floor-dependent text).
	{ "home-h4-waiting", FL_ANY, g_home_waiting },
	{ "home-h4-limited", FL_ANY, g_home_limited },
	{ "home-h4-limited-empty", FL_ANY, g_home_limited_empty },
	{ "setvi-a-no-pps", FL_ANY, g_sa_nopps },
	{ "setvi-a-limited", FL_ANY, g_sa_limited },
	{ "limits-a-onoff-on", FL_ANY, g_la_on },
	{ "limits-a-onoff-off", FL_ANY, g_la_off },
	{ "limits-a-list-minv", FL_ANY, g_la_list_minv },
	{ "limits-a-list-maxv", FL_ANY, g_la_list_maxv },
	{ "limits-a-list-maxi", FL_ANY, g_la_list_maxi },
	{ "limits-a-edit-maxv", FL_ANY, g_la_edit_maxv },
	{ "limits-a-edit-maxi", FL_ANY, g_la_edit_maxi },
	{ "limits-a-no-pps", FL_ANY, g_la_nopps },
	{ "scan-v3-owner-5-pdos", FL_ANY, g_scan_own },
	{ "scan-v3-full-7-pdos", FL_ANY, g_scan_full },
	{ "scan-v3-full-7-pdos-end", FL_ANY, g_scan_full_end },
	{ "scan-scanning", FL_ANY, g_scanning },
	{ "scan-no-answer", FL_ANY, g_scan_noanswer },
	{ "scan-not-supported", FL_ANY, g_scan_notsup },
	{ "scan-waiting", FL_ANY, g_scan_waiting },
	// Step 4d (D60): home items and readback tags, Presets, Readback.
	{ "home-h4-cursor-presets", FL_4000, g_h4_presets },
	{ "home-h4-cursor-presets-f0", FL_0, g_h4_presets },
	{ "home-h4-cursor-readback", FL_4000, g_h4_readback },
	{ "home-h4-cursor-readback-f0", FL_0, g_h4_readback },
	{ "home-h4-readback", FL_4000, g_home_rb },
	{ "home-h4-readback-f0", FL_0, g_home_rb },
	{ "home-h4-readback-cl", FL_4000, g_home_rb_cl },
	{ "home-h4-readback-cl-f0", FL_0, g_home_rb_cl },
	{ "home-h4-readback-limited", FL_ANY, g_home_rb_lim },
	{ "home-h4-readback-cl-limited", FL_ANY, g_home_rb_cl_lim },
	{ "presets-list", FL_0, g_pre_list },
	{ "presets-list-f4000", FL_4000, g_pre_list },
	{ "presets-na", FL_0, g_pre_na },
	{ "presets-na-f4000", FL_4000, g_pre_na },
	{ "presets-list-scrolled", FL_ANY, g_pre_scrolled },
	{ "presets-actions", FL_ANY, g_pre_actions },
	{ "presets-actions-save", FL_ANY, g_pre_actions_save },
	{ "presets-actions-empty", FL_ANY, g_pre_act_empty },
	{ "presets-actions-na", FL_ANY, g_pre_act_na },
	{ "presets-refused-limits", FL_ANY, g_pre_refused_lim },
	{ "presets-actions-fixed", FL_ANY, g_pre_act_fixed },
	{ "readback-menu-off", FL_ANY, g_rbm_off },
	{ "readback-menu-checking", FL_ANY, g_rbm_checking },
	{ "readback-menu-result-none", FL_ANY, g_rbm_none },
	{ "readback-menu-result-full", FL_ANY, g_rbm_full },
	{ "readback-menu-no-pps", FL_ANY, g_rbm_nopps },
	{ "readback-menu-not-supported", FL_ANY, g_rbm_notsup },
	{ "readback-menu-no-answer", FL_ANY, g_rbm_noanswer },
	{ "readback-menu-v-only", FL_ANY, g_rbm_vonly },
	// Step 4d part 2 (D58): the full-screen home (11x27 digits).
	{ "home-full-pps-ok", FL_4000, gf_ok },
	{ "home-full-pps-ok-f0", FL_0, gf_ok },
	{ "home-full-worst-21v", FL_4000, gf_worst },
	{ "home-full-worst-21v-f0", FL_0, gf_worst },
	{ "home-full-5v-fixed", FL_4000, gf_fixed },
	{ "home-full-5v-fixed-f0", FL_0, gf_fixed },
	{ "home-full-refused", FL_4000, gf_refused },
	{ "home-full-refused-f0", FL_0, gf_refused },
	{ "home-full-refused-pps", FL_4000, gf_refused_pps },
	{ "home-full-refused-pps-f0", FL_0, gf_refused_pps },
	{ "home-full-pending", FL_4000, gf_pending },
	{ "home-full-pending-f0", FL_0, gf_pending },
	{ "home-full-readback", FL_4000, gf_rb },
	{ "home-full-readback-f0", FL_0, gf_rb },
	{ "home-full-readback-cl", FL_4000, gf_rb_cl },
	{ "home-full-readback-cl-f0", FL_0, gf_rb_cl },
	{ "home-full-limited", FL_ANY, gf_limited },
	{ "home-full-readback-limited", FL_ANY, gf_rb_lim },
	{ "home-full-readback-cl-limited", FL_ANY, gf_rb_cl_lim },
	{ "home-full-waiting", FL_ANY, gf_waiting },
	{ "home-full-limited-empty", FL_ANY, gf_limited_empty },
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
	// 42 frames for both floors, 29 per floor.
	if ( PPS_V_FLOOR_MV == 0u || PPS_V_FLOOR_MV == 4000u )
		CHECK( compared == 71 );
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
	// Measured output on the large digits. The right column is the set
	// point, 5.00 V and 1.00 A, not the 3.00 A contract. The current digit
	// ends in A.
	panel_meter( true, 1, 5163000u, 0 );
	panel_step( stub_now );
	CHECK( home_v( "5.00V" ) && home_i( "1.00A" ) ); // the window has just opened
	panel_meter( true, 2, 6000000u, 0 );
	panel_step( stub_now );
	CHECK( home_v( "5.00V" ) );
	panel_step( stub_now + PANEL_METER_MS );
	// Mean of 5.163 V and 6.000 V. The right column is still the set point.
	CHECK( home_v( "5.58V" ) && home_i( "0.00A" ) );
	CHECK( state_is( "5V fixed", "5.00V", "1.00A" ) );
	panel_meter( false, 0, 0, 0 );
	panel_step( stub_now );
	CHECK( home_v( "5.00V" ) && home_i( "1.00A" ) );
	CHECK( state_is( "5V fixed", "5.00V", "3.00A" ) );
	// seq 0 is ignored. A repeated seq is ignored. A negative current
	// shows as 0.00 A. The next window replaces the digits.
	stub_now += PANEL_METER_MS;
	panel_meter( true, 0, 9000000u, 0 );
	panel_step( stub_now );
	CHECK( home_v( "5.00V" ) );
	panel_meter( true, 3, 4000000u, -500000 );
	panel_step( stub_now );
	panel_meter( true, 3, 9000000u, 2000000 );
	panel_step( stub_now + PANEL_METER_MS );
	CHECK( home_v( "4.00V" ) && home_i( "0.00A" ) );
	panel_meter( true, 4, 7000000u, 1500000 );
	panel_step( stub_now + PANEL_METER_MS );
	panel_meter( true, 5, 8000000u, 2500000 );
	panel_step( stub_now + 2 * PANEL_METER_MS );
	CHECK( home_v( "7.50V" ) && home_i( "2.00A" ) );
	panel_meter( false, 0, 0, 0 );
	panel_step( stub_now + 2 * PANEL_METER_MS );
	CHECK( home_v( "5.00V" ) && home_i( "1.00A" ) );

	// One menu row: right = next item through the 6 items of the test
	// build, left = previous item, wrap.
	const char *items[] = { "Set V/I", "Limits", "Presets", "Readback", "Test item", "Scan charger" };
	for ( int i = 0; i < 6; i++ )
	{
		clicks( 1 );
		CHECK( menu_is( items[i] ) );
	}
	clicks( -1 );
	CHECK( menu_is( "Test item" ) );
	CHECK( state_is( "5V fixed", "5.00V", "3.00A" ) && home_v( "5.00V" ) );
	// A fast turn: several items at once, with wrap.
	turn( 3 ); // Scan charger, Set V/I, Limits
	CHECK( menu_is( "Limits" ) );
	turn( -4 );
	CHECK( menu_is( "Readback" ) );
	turn( 13 ); // two full rounds and one more
	CHECK( menu_is( "Test item" ) );
	// A hold does nothing here.
	hold();
	CHECK( on_home() && menu_is( "Test item" ) );
	// A press opens the item.
	s_testOpened = 0;
	press();
	CHECK( s_testOpened == 1 );

	// A shell set point shows on home.
	shell_set( "set 9 1.5" );
	CHECK( state_is( "PPS OK", "9.00V", "1.50A" ) && home_v( "9.00V" ) && home_i( "1.50A" ) );
	shell_set( "5v" );
	CHECK( state_is( "5V fixed", "5.00V", "3.00A" ) && home_v( "5.00V" ) && home_i( "1.00A" ) );
	(void)take_text();
}

// Set V/I list mode (model A, D32).
static void test_setvi_list( void )
{
	start_5v();
	open_setvi();
	CHECK( on_setvi() && sv_v( "5.00V", true, false ) && sv_i( "1.00A", false, false ) );
	CHECK( sv_side( PPS_V_FLOOR_MV == 4000u ? "4.0-11.0V max 3.00A" : "3.3-11.0V max 3.00A", false ) );
	CHECK( no_redraw() );
	// Right/left move the pointer down/up (D62); it wraps at both ends.
	clicks( 1 );
	CHECK( sv_v( "5.00V", false, false ) && sv_i( "1.00A", true, false ) );
	clicks( 1 ); // I -> V
	CHECK( sv_v( "5.00V", true, false ) );
	clicks( -1 ); // V -> I
	CHECK( sv_i( "1.00A", true, false ) );
	clicks( -1 );
	CHECK( sv_v( "5.00V", true, false ) );
	// A fast turn wraps too. Nothing is sent.
	int n = stub_ntx;
	turn( 3 );
	CHECK( sv_i( "1.00A", true, false ) );
	turn( -5 );
	run( 3000 );
	CHECK( sv_v( "5.00V", true, false ) && stub_ntx == n );
	// Hold: home, menu on "Set V/I".
	hold();
	CHECK( on_home() && menu_is( "Set V/I" ) );
	// Each open starts on V in list mode.
	press();
	clicks( 1 );
	hold();
	press();
	CHECK( sv_v( "5.00V", true, false ) );
	(void)take_text();
}

// Set V/I edit mode: steps, clamps, the 3 s send (D32, D33, D34).
static void test_setvi_edit( void )
{
	char t[VIEW_MAX + 1];
	start_5v();
	open_setvi();
	press(); // edit V
	CHECK( sv_v( "5.00V", true, true ) && sv_side( PPS_V_FLOOR_MV == 4000u ? "4.0-11.0V max 3.00A" : "3.3-11.0V max 3.00A", true ) );
	CHECK( no_redraw() );
	CHECK( !gfx_get( panel_gfx(), 8, 50 ) ); // same value: no bar

	// One step up; the send at 3000 ms after the last turn, not 2999.
	// The bar frame shows at once. The fill is full just before the send.
	int n = stub_ntx;
	clicks( 1 );
	CHECK( sv_v( "5.10V", true, true ) );
	CHECK( gfx_get( panel_gfx(), 8, 50 ) && !gfx_get( panel_gfx(), 9, 51 ) );
	run( PANEL_SAVE_MS ); // to 2999 ms
	CHECK( stub_ntx == n && !s_pe.targetPending && sv_v( "5.10V", true, true ) );
	CHECK( gfx_get( panel_gfx(), 9, 51 ) && gfx_get( panel_gfx(), 117, 51 ) );
	CHECK( !gfx_get( panel_gfx(), 118, 51 ) );
	run( 1 ); // 3000 ms: the send
	CHECK( s_pe.targetPending && sv_v( "5.10V", true, false ) ); // list mode, pointer on V
	CHECK( !gfx_get( panel_gfx(), 8, 50 ) );
	run( 1 );
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 4, 5100, 1000 ) );
	accept_and_ready();
	run( 3000 );
	CHECK( stub_ntx == n + 1 && s_pe.active.mv == 5100 );

	// The timer restarts at each turn.
	n = stub_ntx;
	press();
	turn( 5 );
	run( 1500 );
	clicks( -2 );
	run( 1500 );
	CHECK( stub_ntx == n && sv_v( "5.40V", true, true ) );
	// A turn with no change of the value restarts it too.
	clicks( 1 );
	clicks( -1 );
	run( PANEL_SAVE_MS + 2 );
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 4, 5400, 1000 ) );
	accept_and_ready();

	// I: clamp at 1.00 A and at the APDO limit (3.00 A at 5.40 V).
	clicks( 1 ); // pointer on I
	press();
	clicks( -1 );
	CHECK( sv_i( "1.00A", true, true ) );
	turn( 60 );
	CHECK( sv_i( "3.00A", true, true ) );
	save();
	CHECK( sv_i( "3.00A", true, false ) ); // the pointer stays on I
	accept_and_ready();

	// V up to 5.90 V keeps 3.00 A; the next step cuts it to 2.75 A (D3).
	clicks( 1 ); // pointer on V
	press();
	clicks( 5 );
	CHECK( sv_v( "5.90V", true, true ) && sv_i( "3.00A", false, true ) );
	clicks( 1 );
	CHECK( sv_v( "6.00V", true, true ) && sv_i( "2.75A", false, true ) );
	clicks( -1 );
	// Back at 5.90 V before the save: the current in force (3.00 A) again.
	CHECK( sv_v( "5.90V", true, true ) && sv_i( "3.00A", false, true ) );
	// Clamp at both ends of the range.
	turn( 100 );
	CHECK( sv_v( "11.00V", true, true ) );
	turn( -100 );
	view_volts( MIN_MV, t );
	CHECK( sv_v( t, true, true ) );
	n = stub_ntx;
	save();
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 4, MIN_MV, 3000 ) );
	accept_and_ready();

	// An edit with no step sends nothing.
	n = stub_ntx;
	press();
	save();
	CHECK( stub_ntx == n && !s_pe.targetPending );
	// An edit that ends at its start value sends nothing and shows no bar (D34).
	press();
	clicks( 3 );
	CHECK( gfx_get( panel_gfx(), 8, 50 ) );
	clicks( -3 );
	CHECK( !gfx_get( panel_gfx(), 8, 50 ) );
	save();
	CHECK( stub_ntx == n && !s_pe.targetPending );
	// Hold in list mode: home.
	hold();
	CHECK( on_home() && state_is( "PPS OK", t, "3.00A" ) && home_v( t ) && home_i( "3.00A" ) );
	(void)take_text();

	// From fixed 5 V: one step up and one down, then 3 s: no Request, the
	// fixed contract stays (owner, D34).
	start_5v();
	n = stub_ntx;
	open_setvi();
	press();
	clicks( 1 );
	clicks( -1 );
	save();
	run( 100 );
	CHECK( stub_ntx == n && s_pe.active.kind == CT_FIXED && !s_pe.targetPending );

	// An end value equal to the active contract (but not the start value):
	// PE_REQ_SAME, no Request, a pending target is cancelled.
	g_own_9v();
	stub_txOk = false; // Rp = SinkTxNG: the target waits
	console_exec( "set 9.2 1.5" ); // target 9.20 V, not sent yet
	open_setvi(); // the panel shows the target
	CHECK( sv_v( "9.20V", true, false ) );
	n = stub_ntx;
	press();
	clicks( -2 ); // 9.00 V = the active contract
	save();
	CHECK( stub_ntx == n && !s_pe.targetPending && s_pe.target.mv == 9000 );
	stub_txOk = true;
	run( 100 );
	CHECK( stub_ntx == n && s_pe.active.mv == 9000 );
	(void)take_text();
}

// The save at a busy policy, REFUSED on home, no PPS range.
static void test_setvi_commit( void )
{
	// BUSY at the save: the commit goes in a later pass, also after the
	// user went home.
	start_5v();
	open_setvi();
	press();
	clicks( 2 );
	run( PANEL_SAVE_MS - 1 );
	console_exec( "set 9 1.5" );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	int n = stub_ntx;
	run( 3 ); // the save: BUSY
	CHECK( stub_ntx == n && sv_v( "5.20V", true, false ) );
	hold();
	CHECK( on_home() && home_v( "5.20V" ) ); // the saved value waits
	accept_and_ready();
	CHECK( s_pe.active.mv == 9000 );
	panel_step( stub_now ); // the commit is accepted now
	step();
	// The saved voltage with the current in force now (the shell's 1.50 A).
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 4, 5200, 1500 ) );
	accept_and_ready();
	panel_step( stub_now );
	CHECK( state_is( "PPS OK", "5.20V", "1.50A" ) );

	// REFUSED shows on home: the charger drops its APDOs before the save.
	open_setvi();
	press();
	clicks( 1 );
	give_caps( BENCH_PDO, 3, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	CHECK( s_pe.active.kind == CT_FIXED );
	n = stub_ntx;
	save();
	CHECK( stub_ntx == n );
	hold();
	CHECK( state_is( "REFUSED", "5.00V", "3.00A" ) && home_range( "no PPS", "" ) );
	run( 3000 );
	CHECK( state_is( "REFUSED", "5.00V", "3.00A" ) );
	CHECK( no_redraw() );
	// With no PPS range the set point does not move.
	open_setvi();
	CHECK( sv_side( "no PPS", false ) );
	press();
	clicks( 1 );
	CHECK( sv_v( "5.00V", true, true ) );
	save();
	CHECK( stub_ntx == n );
	// New capabilities end the REFUSED text.
	hold();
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
	clicks( 1 );
	press();
	clicks( 20 ); // 2.00 A
	save();
	accept_and_ready();
	clicks( 1 );
	press();
	clicks( 9 );
	CHECK( sv_v( "5.90V", true, true ) && sv_i( "2.00A", false, true ) );
	clicks( 1 );
	CHECK( sv_v( "9.00V", true, true ) && sv_i( "2.00A", false, true ) );
	clicks( -1 );
	CHECK( sv_v( "5.90V", true, true ) );
	turn( 3 ); // one fast turn over the gap and back: 9.00, 9.10, 9.20 V
	CHECK( sv_v( "9.20V", true, true ) );
	turn( -3 );
	CHECK( sv_v( "5.90V", true, true ) );
	int n = stub_ntx;
	save();
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 2, 5900, 2000 ) );
	accept_and_ready();
	(void)take_text();
}

// Limits screen (D32, D35, D36, D39).
static void test_limits( void )
{
	g_own_9v();
	CHECK( !s_pe.user.on );
	open_limits();
	char lo[VIEW_MAX + 1];
	view_volts( LIM_V_LO, lo );
	CHECK( on_limits() && limits_is( "off", lo, "21.00V", "5.00A", 0, false, "PPS 3.3-11.0V 3.00A" ) );
	CHECK( no_redraw() );
	// The pointer wraps (D62): row 1 left to row 4, row 4 right to row 1.
	clicks( -1 );
	CHECK( limits_is( "off", lo, "21.00V", "5.00A", 3, false, "PPS 3.3-11.0V 3.00A" ) );
	clicks( 1 );
	CHECK( limits_is( "off", lo, "21.00V", "5.00A", 0, false, "PPS 3.3-11.0V 3.00A" ) );
	turn( 7 ); // a fast turn wraps too
	CHECK( limits_is( "off", lo, "21.00V", "5.00A", 3, false, "PPS 3.3-11.0V 3.00A" ) );
	turn( -11 );
	CHECK( limits_is( "off", lo, "21.00V", "5.00A", 0, false, "PPS 3.3-11.0V 3.00A" ) );

	// A press on the switch row: on at once (no edit mode), values stay.
	press();
	CHECK( s_pe.user.on && limits_is( "on", lo, "21.00V", "5.00A", 0, false, "PPS 3.3-11.0V 3.00A" ) );
	CHECK( !s_pe.targetPending ); // the defaults cut nothing
	press();
	CHECK( !s_pe.user.on );
	press();

	// Edit max V: steps, bounds, min <= max; the save clamps the live set
	// point and its Request goes out.
	clicks( 1 );
	clicks( 1 ); // max V
	press();
	CHECK( limits_is( "on", lo, "21.00V", "5.00A", 2, true, "PPS 3.3-11.0V 3.00A" ) );
	clicks( 1 ); // 21.00 V is the top
	CHECK( limits_is( "on", lo, "21.00V", "5.00A", 2, true, "PPS 3.3-11.0V 3.00A" ) );
	turn( -140 ); // 7.00 V
	CHECK( limits_is( "on", lo, "7.00V", "5.00A", 2, true, "PPS 3.3-11.0V 3.00A" ) );
	CHECK( s_pe.user.maxMv == LIM_V_HI ); // takes effect at the save
	int n = stub_ntx;
	run( PANEL_SAVE_MS + 1 );
	CHECK( s_pe.user.maxMv == 7000 && s_pe.targetPending && s_pe.target.mv == 7000 );
	CHECK( limits_is( "on", lo, "7.00V", "5.00A", 2, false, "PPS 3.3-11.0V 3.00A" ) );
	run( 1 );
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 5, 7000, 1500 ) );
	accept_and_ready();
	// Max V down to min V: it stops at min V.
	press();
	turn( -100 );
	CHECK( limits_is( "on", lo, lo, "5.00A", 2, true, "PPS 3.3-11.0V 3.00A" ) );
	clicks( 20 ); // back up to MIN + 2.00 V (below 7.00 V)
	save();
	accept_and_ready();
	// Min V up to max V: it stops at max V.
	char hi[VIEW_MAX + 1];
	view_volts( (uint16_t)( LIM_V_LO + 2000u ), hi );
	clicks( -1 ); // min V
	press();
	turn( 100 );
	CHECK( limits_is( "on", hi, hi, "5.00A", 1, true, "PPS 3.3-11.0V 3.00A" ) );
	turn( -100 );
	CHECK( limits_is( "on", lo, hi, "5.00A", 1, true, "PPS 3.3-11.0V 3.00A" ) );
	save();
	// Max I: 1.00 A to 5.00 A; a lower max I cuts the current.
	clicks( -1 ); // switch
	clicks( -1 ); // max I (wrap)
	press();
	clicks( 3 );
	CHECK( limits_is( "on", lo, hi, "5.00A", 3, true, "PPS 3.3-11.0V 3.00A" ) );
	turn( -100 );
	CHECK( limits_is( "on", lo, hi, "1.00A", 3, true, "PPS 3.3-11.0V 3.00A" ) );
	n = stub_ntx;
	save();
	uint16_t top = (uint16_t)( LIM_V_LO + 2000u ); // max V now
	CHECK( s_pe.user.maxMa == 1000 && last_tx()->obj[0] == pd_rdo_pps( top <= 5900u ? 4 : 5, top, 1000 ) );
	accept_and_ready();
	// Hold: home; the range is the effective range with the L tag.
	hold();
	CHECK( on_home() && menu_is( "Limits" ) && state_is( "PPS OK", hi, "1.00A" ) );
	char r1[24];
	snprintf( r1, sizeof( r1 ), "%u.%u-%u.%uV", LIM_V_LO / 1000u, LIM_V_LO / 100u % 10u, top / 1000u,
		top / 100u % 10u );
	CHECK( home_range( r1, "max 1.00A" ) );
	CHECK( gfx_get( panel_gfx(), 65, 32 ) ); // the tag
	// Limits off: the charger range again; the values stay.
	open_limits();
	press();
	CHECK( !s_pe.user.on && s_pe.user.maxMv == top && s_pe.user.maxMa == 1000 );
	CHECK( limits_is( "off", lo, hi, "1.00A", 0, false, "PPS 3.3-11.0V 3.00A" ) );
	hold();
	CHECK( home_range( OWN_R1, "max 3.00A" ) && !gfx_get( panel_gfx(), 65, 32 ) );
	// On, nothing cut: no tag (the frame equals home-h4-side-state-one-row).
	shell_set( "set 9 1.5" );
	shell_limits( PPS_V_FLOOR_MV == 4000u ? "4 21 5" : "3.3 21 5", true );
	clicks( -1 ); // menu on "Set V/I"
	CHECK( s_pe.user.on && menu_is( "Set V/I" ) );
	CHECK( golden_eq( PPS_V_FLOOR_MV == 4000u ? "home-h4-side-state-one-row" : "home-h4-side-state-one-row-f0" ) );
	(void)take_text();
}

// Scan list with a pointer (D45): wrap, scroll, open, new capabilities.
static void test_scan_list( void )
{
	// 5 rows: the pointer moves and wraps, no scroll bar.
	g_scan_own();
	CHECK( scan_list_is( OWN_ROWS, 5, 0, 0 ) );
	CHECK( no_redraw() );
	clicks( 1 );
	CHECK( scan_list_is( OWN_ROWS, 5, 1, 0 ) );
	clicks( -1 );
	clicks( -1 ); // row 1 left: row 5, rows 3-5 show
	CHECK( scan_list_is( OWN_ROWS, 5, 4, 1 ) );
	clicks( 1 ); // row 5 right: row 1
	CHECK( scan_list_is( OWN_ROWS, 5, 0, 0 ) );
	// The active 5 V row sends nothing and shows no note. Hold: home.
	int n = stub_ntx;
	press();
	CHECK( scan_list_is( OWN_ROWS, 5, 0, 0 ) && stub_ntx == n );
	hold();
	CHECK( on_home() && menu_is( "Scan charger" ) );

	// 7 rows (D62): left on row 1 shows rows 3-7 (pointer on 7); right then
	// shows rows 1-5 (pointer on 1). Steps keep the pointer visible.
	g_scan_full();
	CHECK( scan_list_is( FULL_ROWS, 7, 0, 0 ) );
	clicks( -1 );
	CHECK( scan_list_is( FULL_ROWS, 7, 6, 3 ) && golden_eq( "scan-v3-full-7-pdos-end" ) );
	clicks( 1 );
	CHECK( scan_list_is( FULL_ROWS, 7, 0, 0 ) && golden_eq( "scan-v3-full-7-pdos" ) );
	clicks( 4 );
	CHECK( scan_list_is( FULL_ROWS, 7, 4, 1 ) );
	clicks( 1 );
	CHECK( scan_list_is( FULL_ROWS, 7, 5, 2 ) );
	clicks( 1 );
	CHECK( scan_list_is( FULL_ROWS, 7, 6, 3 ) );
	clicks( -4 );
	CHECK( scan_list_is( FULL_ROWS, 7, 2, 2 ) );
	clicks( -1 );
	CHECK( scan_list_is( FULL_ROWS, 7, 1, 1 ) );
	CHECK( no_redraw() );
	// A fast turn: many rows at once, with wrap, the pointer visible.
	turn( 4 ); // row 6
	CHECK( scan_list_is( FULL_ROWS, 7, 5, 2 ) );
	turn( 10 ); // row 6 -> row 2 (wrap)
	CHECK( scan_list_is( FULL_ROWS, 7, 1, 1 ) );
	turn( -3 ); // row 2 -> row 6 (wrap)
	CHECK( scan_list_is( FULL_ROWS, 7, 5, 2 ) );
	turn( -4 );

	// New capabilities with fewer rows: the pointer and the first row clamp.
	clicks( 5 ); // row 7
	give_caps( FULL_PDO, 6, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	CHECK( scan_list_is( FULL_ROWS, 6, 5, 2 ) );
	give_caps( FULL_PDO, 5, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	CHECK( scan_list_is( FULL_ROWS, 5, 4, 1 ) );

	// A new open starts on row 1.
	hold();
	press();
	pass();
	give_caps( FULL_PDO, 7, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	CHECK( scan_list_is( FULL_ROWS, 7, 0, 0 ) );
	(void)take_text();
}

// A charger that answers at once (for the rescan tests): caps for
// Get_Source_Cap (unless s_srcMute), Accept and PS_RDY for each Request.
static const uint32_t *s_srcPdo = BENCH_PDO;
static uint8_t s_srcN = 5;
static bool s_srcMute;     // Get_Source_Cap gets no answer
static bool s_srcNotSup;   // Get_Source_Cap gets Not_Supported
static int s_gsc;          // Get_Source_Cap count
static uint32_t s_gscMs[64];

static void src_run( uint32_t ms )
{
	for ( uint32_t i = 0; i < ms; i++ )
	{
		int n = stub_ntx;
		pass();
		for ( int k = n; k < stub_ntx; k++ )
			if ( !stub_tx[k].hardReset && pd_is_ctrl( stub_tx[k].header, PD_CTRL_GET_SOURCE_CAP ) )
			{
				if ( s_gsc < 64 )
					s_gscMs[s_gsc] = stub_now;
				s_gsc++;
			}
		if ( s_pe.state == PE_WAIT_SRC_CAP && stub_ntx > n )
		{
			if ( s_srcNotSup )
				stub_rx_ctrl( PD_CTRL_NOT_SUPPORTED );
			else if ( !s_srcMute )
				give_caps( s_srcPdo, s_srcN, BENCH_CAPS_HDR );
		}
		else if ( s_pe.state == PE_WAIT_ACCEPT && stub_ntx > n )
			stub_rx_ctrl( PD_CTRL_ACCEPT );
		else if ( s_pe.state == PE_WAIT_PS_RDY )
			stub_rx_ctrl( PD_CTRL_PS_RDY );
		stub_now++;
	}
}

// Scan charger rescans every 3 s while it is open (owner, step 4c).
static void test_scan_rescan( void )
{
	g_own_9v();
	uint32_t rdo = s_pe.active.rdo;
	uint32_t ka = s_pe.c.keepAlive;
	s_srcPdo = BENCH_PDO;
	s_srcN = 5;
	s_srcMute = s_srcNotSup = false;
	s_gsc = 0;
	press(); // open Scan charger
	CHECK( scan_msg_is( "scanning" ) );
	src_run( 100 );
	CHECK( s_gsc == 1 && scan_list_is( OWN_ROWS, 5, 0, 0 ) );
	clicks( 1 );
	CHECK( scan_list_is( OWN_ROWS, 5, 1, 0 ) );

	// Cadence: 3 s after each answer; the same caps: no redraw, the
	// contract stays, each answer gets the Request of the set point.
	panel_gfx()->dirty = 0;
	int req = (int)s_pe.c.requests;
	src_run( 10000 );
	CHECK( s_gsc == 4 && panel_gfx()->dirty == 0 && scan_list_is( OWN_ROWS, 5, 1, 0 ) );
	for ( int i = 1; i < s_gsc && i < 64; i++ )
		CHECK( s_gscMs[i] - s_gscMs[i - 1] >= PANEL_RESCAN_MS && s_gscMs[i] - s_gscMs[i - 1] <= PANEL_RESCAN_MS + 10 );
	CHECK( s_pe.active.rdo == rdo && s_pe.active.kind == CT_PPS && s_pe.c.hardResetTx == 0 );
	CHECK( (int)( s_pe.c.requests - s_pe.c.keepAlive ) - ( req - (int)ka ) >= 3 ); // one Request per answer
	CHECK( s_pe.c.softResetTx == 0 && s_pe.c.protocolErr == 0 );
	clicks( -1 );
	CHECK( golden_eq( "scan-v3-owner-5-pdos" ) );

	// New caps: the list updates in place.
	s_srcPdo = FULL_PDO;
	s_srcN = 7;
	src_run( 3100 );
	CHECK( scan_list_is( FULL_ROWS, 7, 0, 0 ) );
	clicks( -1 ); // row 7, rows 5-7 show
	CHECK( scan_list_is( FULL_ROWS, 7, 6, 3 ) );
	// Fewer rows: the pointer clamps.
	s_srcPdo = BENCH_PDO;
	s_srcN = 5;
	src_run( 3100 );
	CHECK( scan_list_is( OWN_ROWS, 5, 4, 1 ) );

	// A failed later scan keeps the list: no answer, then Not_Supported.
	s_srcMute = true;
	panel_gfx()->dirty = 0;
	int g = s_gsc;
	src_run( 3100 );
	CHECK( s_gsc == g + 1 && s_pe.srcCapResult == SCR_TIMEOUT && scan_list_is( OWN_ROWS, 5, 4, 1 ) );
	CHECK( panel_gfx()->dirty == 0 );
	s_srcMute = false;
	s_srcNotSup = true;
	src_run( 3100 );
	CHECK( s_pe.srcCapResult == SCR_NOT_SUP && scan_list_is( OWN_ROWS, 5, 4, 1 ) );
	s_srcNotSup = false;

	// Leaving the screen stops the rescans.
	hold();
	g = s_gsc;
	src_run( 10000 );
	CHECK( s_gsc == g && on_home() );

	// No list yet: the status text stays during the later scans.
	start_5v();
	s_srcMute = true;
	s_gsc = 0;
	press();
	src_run( 100 );
	CHECK( scan_msg_is( "no answer" ) );
	panel_gfx()->dirty = 0;
	src_run( 3100 );
	CHECK( s_gsc == 2 && scan_msg_is( "no answer" ) && panel_gfx()->dirty == 0 );
	// Then an answer: the list.
	s_srcMute = false;
	src_run( 3100 );
	CHECK( scan_list_is( OWN_ROWS, 5, 0, 0 ) );

	// A Request in flight: the rescan waits for it (BUSY).
	console_exec( "set 9 1.5" );
	g = s_gsc;
	uint32_t t = stub_now;
	src_run( 3100 );
	CHECK( s_gsc == g + 1 && s_pe.active.mv == 9000 );
	CHECK( stub_now - t > PANEL_RESCAN_MS );
	hold();
	(void)take_text();
}

// Review findings 1, 5 and 6 on the panel: a rescan answer never raises
// the set point; a failed flash save goes again; a Limits save keeps a
// shell change made during the edit.
static void test_review_panel( void )
{
	// 1. Rescan with caps that offer PPS only from 9 V: from PPS 7 V the
	// board goes to fixed 5 V, not up to 9 V.
	static const uint32_t high[2] = { 0x0801912cu, 0xc0dc5a3cu };
	g_own_9v();
	shell_set( "set 7 1.5" );
	s_srcPdo = high;
	s_srcN = 2;
	s_srcMute = s_srcNotSup = false;
	int n = stub_ntx;
	press(); // Scan charger
	src_run( 200 );
	bool up = false;
	for ( int i = n; i < stub_ntx; i++ )
		if ( !stub_tx[i].hardReset && PD_HDR_TYPE( stub_tx[i].header ) == PD_DATA_REQUEST &&
			stub_tx[i].nobj == 1 && RDO_POS( stub_tx[i].obj[0] ) > 1 && RDO_PPS_MV( stub_tx[i].obj[0] ) > 7000 )
			up = true;
	CHECK( !up && s_pe.active.kind == CT_FIXED );
	hold();
	s_srcPdo = BENCH_PDO;
	s_srcN = 5;
	(void)take_text();

	// 5. A failed flash save of a Limits edit goes again when the user
	// leaves the screen.
	start_5v();
	fake_flash_reset();
	settings_init( &fake_flash_port );
	settings_t st;
	settings_load( &st );
	open_limits();
	clicks( 2 ); // max V
	press();
	clicks( -1 ); // 20.90 V
	fake_flip = 3; // the program changes one byte: read-back differs
	save();
	run( 300 );
	CHECK( settings_state() == SET_FAILED && s_pe.user.maxMv == 20900 );
	hold(); // home: the save goes again
	CHECK( settings_state() == SET_PENDING );
	run( 300 );
	CHECK( settings_state() == SET_SAVED );
	settings_init( &fake_flash_port );
	CHECK( settings_load( &st ) == SET_LOAD_OK && st.lim.maxMv == 20900 );
	// The same with an edit back to the same value: the save goes again.
	open_limits();
	clicks( 2 );
	press();
	clicks( -1 );
	fake_flip = 3;
	save();
	run( 300 );
	CHECK( settings_state() == SET_FAILED );
	press();
	clicks( 1 );
	clicks( -1 ); // the same value as now
	save();
	run( 300 );
	CHECK( settings_state() == SET_SAVED );
	hold();

	// 6. A shell "limit" during a Limits edit stays; only the edited value
	// is applied at the save.
	open_limits();
	clicks( 2 ); // max V
	press();
	console_exec( "limit 4 20.8 3" ); // max I 3.00 A from the shell
	clicks( -10 ); // the edit copy: 19.80 V
	save();
	CHECK( s_pe.user.maxMv == 19800 && s_pe.user.maxMa == 3000 && s_pe.user.minMv == 4000 );
	hold();
	settings_init( 0 );
	(void)take_text();
}

// Scan status texts, BUSY retry, NO_CAPS retry.
static void test_scan_status( void )
{
	start_5v();
	press();
	CHECK( on_scan() && scan_msg_is( "scanning" ) );
	int n = stub_ntx;
	pass();
	CHECK( stub_ntx == n + 1 && pd_is_ctrl( last_tx()->header, PD_CTRL_GET_SOURCE_CAP ) );
	run( T_SENDER_RESPONSE_MS + 2 );
	CHECK( s_pe.state == PE_READY && scan_msg_is( "no answer" ) );
	hold();
	press();
	pass();
	stub_rx_ctrl( PD_CTRL_NOT_SUPPORTED );
	pass();
	CHECK( scan_msg_is( "not supported" ) );
	hold();

	// BUSY: the scan goes when the negotiation ends.
	console_exec( "set 9 1.5" );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	n = stub_ntx;
	press();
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
	CHECK( scan_list_is( OWN_ROWS, 5, 0, 0 ) );

	// No caps yet: "waiting"; the scan goes when the caps have come.
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0 );
	panel_begin();
	pass();
	CHECK( state_is( "waiting", "", "" ) && home_range( "no PPS", "" ) );
	press();
	CHECK( scan_msg_is( "waiting" ) );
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

// The switch level and the counter (knob()) through keys_step() into the
// panel, one pass per ms.
static void run_keys( bool down, uint32_t ms )
{
	for ( uint32_t i = 0; i < ms; i++ )
	{
		key_ev_t ev;
		step();
		if ( keys_step( down, s_count, stub_now, &ev ) )
			panel_key( &ev, stub_now );
		panel_step( stub_now );
		answer_keepalive();
		stub_now++;
	}
}

// Model A through the real key layer (D32, D33, D63): press to open, edit
// and save; the 3 s send waits for the switch.
static void test_keys_model_a( void )
{
	start_5v();
	keys_start();
	knob( 1 );
	run_keys( UP, 10 );
	CHECK( menu_is( "Set V/I" ) );
	int n = stub_ntx;
	// A press opens Set V/I at the release (list mode).
	run_keys( DOWN, 100 );
	CHECK( on_home() );
	run_keys( UP, 100 );
	CHECK( on_setvi() && sv_v( "5.00V", true, false ) );
	// The next press: edit mode.
	run_keys( DOWN, 100 );
	run_keys( UP, 30 );
	CHECK( sv_v( "5.00V", true, true ) );
	run_keys( UP, PANEL_SAVE_MS - 50 );
	CHECK( sv_v( "5.00V", true, true ) ); // still in edit mode
	// A fast turn: 4 clicks in one pass. It restarts the 3 s.
	knob( 4 );
	run_keys( UP, PANEL_SAVE_MS - 10 );
	CHECK( sv_v( "5.40V", true, true ) && stub_ntx == n );
	knob( -1 );
	run_keys( UP, PANEL_SAVE_MS - 10 );
	CHECK( sv_v( "5.30V", true, true ) && stub_ntx == n );
	// A press that starts 10 ms before the edge holds the 3 s send; its
	// release saves at once.
	run_keys( DOWN, 400 );
	CHECK( sv_v( "5.30V", true, true ) && stub_ntx == n && !s_pe.targetPending );
	run_keys( UP, 30 );
	CHECK( sv_v( "5.30V", true, false ) ); // saved, pointer on V
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 4, 5300, 1000 ) );
	accept_and_ready();
	run_keys( UP, PANEL_SAVE_MS + 500 ); // the 3 s timer does not send again
	CHECK( stub_ntx == n + 1 && sv_v( "5.30V", true, false ) );
	// With no press: the send 3 s after the last click.
	run_keys( DOWN, 100 );
	run_keys( UP, 100 );
	knob( -1 );
	run_keys( UP, PANEL_SAVE_MS );
	CHECK( sv_v( "5.20V", true, true ) && stub_ntx == n + 1 );
	run_keys( UP, 2 );
	CHECK( sv_v( "5.20V", true, false ) );
	CHECK( stub_ntx == n + 2 && last_tx()->obj[0] == pd_rdo_pps( 4, 5200, 1000 ) );
	accept_and_ready();
	// List mode: one click right moves down (D62); hold: home at 700 ms,
	// not at the release, and the release does nothing.
	knob( 1 );
	run_keys( UP, 100 );
	CHECK( sv_i( "1.00A", true, false ) );
	run_keys( DOWN, KEYS_LONG_MS );
	CHECK( on_setvi() );
	run_keys( DOWN, KEYS_DEBOUNCE_MS + 10 );
	CHECK( on_home() );
	run_keys( DOWN, 1000 );
	run_keys( UP, 100 );
	CHECK( on_home() && menu_is( "Set V/I" ) );
	// Limits: a press on the switch row toggles once.
	knob( 1 );
	run_keys( UP, 100 );
	CHECK( menu_is( "Limits" ) );
	run_keys( DOWN, 100 );
	run_keys( UP, 100 );
	CHECK( on_limits() && !s_pe.user.on );
	run_keys( DOWN, 600 );
	run_keys( UP, 100 );
	CHECK( s_pe.user.on && on_limits() );
	(void)take_text();
}

// Edit end with a press (D63): one save at once, then none.
static void test_press_save( void )
{
	g_own_9v();
	open_setvi();
	int n = stub_ntx;
	press();
	clicks( 3 );
	press();
	CHECK( sv_v( "9.30V", true, false ) && s_pe.targetPending && s_pe.target.mv == 9300 );
	pass();
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 5, 9300, 1500 ) );
	accept_and_ready();
	run( 2 * PANEL_SAVE_MS );
	CHECK( stub_ntx == n + 1 && s_pe.active.mv == 9300 );
	// I: the pointer stays on I.
	clicks( 1 );
	press();
	turn( -4 );
	press();
	CHECK( sv_i( "1.30A", true, false ) );
	pass();
	CHECK( stub_ntx == n + 2 && last_tx()->obj[0] == pd_rdo_pps( 5, 9300, 1300 ) );
	accept_and_ready();
	// The press moves the knob one click, 8 ms after the contact closes: the
	// value that the user saw is saved, with no step in the list after it.
	keys_start();
	drive( DOWN, 100 );
	drive( UP, 100 ); // edit I
	knob( 2 );
	drive( UP, 100 );
	CHECK( sv_i( "1.40A", true, true ) );
	drive( DOWN, 8 );
	knob( 1 );
	drive( DOWN, 100 );
	CHECK( sv_i( "1.40A", true, true ) );
	drive( UP, 300 ); // the knob rests in the new click
	CHECK( sv_i( "1.40A", true, false ) && s_pe.active.ma == 1400 );
	drive( DOWN, 100 );
	drive( UP, 100 );
	knob( -2 );
	drive( UP, 100 );
	drive( DOWN, 100 );
	drive( UP, 300 );
	CHECK( sv_i( "1.30A", true, false ) && s_pe.active.ma == 1300 );
	n = stub_ntx - 2;
	// No change, or back at the start value: nothing is sent.
	press();
	press();
	press();
	clicks( 2 );
	turn( -2 );
	press();
	CHECK( sv_i( "1.30A", true, false ) );
	run( 2 * PANEL_SAVE_MS );
	CHECK( stub_ntx == n + 2 && !s_pe.targetPending );

	// BUSY at the press: the saved value goes later, not the value of an
	// edit that starts before that.
	clicks( 1 ); // pointer on V
	press();
	clicks( 1 ); // 9.40 V
	console_exec( "set 8 1.5" );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	n = stub_ntx;
	press(); // the save: BUSY
	press(); // a new edit
	clicks( 5 );
	pass();
	CHECK( stub_ntx == n && sv_v( "9.90V", true, true ) );
	accept_and_ready();
	panel_step( stub_now );
	CHECK( s_pe.target.mv == 9400 && sv_v( "9.90V", true, true ) );
	step();
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 5, 9400, 1500 ) );
	accept_and_ready();
	hold(); // cancel the new edit
	CHECK( sv_v( "9.40V", true, false ) );
	run( 2 * PANEL_SAVE_MS );
	CHECK( stub_ntx == n + 1 && s_pe.active.mv == 9400 );
	(void)take_text();

	// Limits: one save and one flash write.
	start_5v();
	fake_flash_reset();
	settings_init( &fake_flash_port );
	settings_t st;
	settings_load( &st );
	open_limits();
	clicks( 2 ); // max V
	press();
	turn( -10 );
	CHECK( s_pe.user.maxMv == LIM_V_HI );
	press();
	CHECK( s_pe.user.maxMv == LIM_V_HI - 1000u && settings_state() == SET_PENDING );
	run( 300 );
	CHECK( settings_state() == SET_SAVED && fake_programs == 1 );
	run( PANEL_SAVE_MS + 300 );
	CHECK( fake_programs == 1 );
	settings_init( 0 );
	(void)take_text();
}

// A hold in edit mode (D63): nothing is sent or saved, the old value shows,
// back to the list (not home).
static void test_edit_cancel( void )
{
	g_own_9v();
	open_setvi();
	int n = stub_ntx;
	press();
	turn( 5 );
	CHECK( sv_v( "9.50V", true, true ) );
	hold();
	CHECK( on_setvi() && sv_v( "9.00V", true, false ) && sv_i( "1.50A", false, false ) );
	run( 2 * PANEL_SAVE_MS );
	CHECK( stub_ntx == n && !s_pe.targetPending && s_pe.active.mv == 9000 );
	hold(); // the next hold: home
	CHECK( on_home() && state_is( "PPS OK", "9.00V", "1.50A" ) );

	// A voltage edit that cut the current (D3): both values come back.
	shell_set( "set 5.9 3" );
	open_setvi();
	press();
	clicks( 1 );
	CHECK( sv_v( "6.00V", true, true ) && sv_i( "2.75A", false, true ) );
	n = stub_ntx;
	hold();
	CHECK( sv_v( "5.90V", true, false ) && sv_i( "3.00A", false, false ) );
	run( 3000 );
	CHECK( stub_ntx == n );

	// Through the key layer: the cancel comes at 700 ms, the rest of the
	// hold and the release do nothing. The hold starts just before the 3 s.
	keys_start();
	uint32_t req = s_pe.c.requests - s_pe.c.keepAlive;
	drive( DOWN, 100 );
	drive( UP, 100 );
	knob( -3 );
	drive( UP, PANEL_SAVE_MS - 10 );
	CHECK( sv_v( "5.60V", true, true ) );
	drive( DOWN, KEYS_LONG_MS );
	CHECK( sv_v( "5.60V", true, true ) );
	drive( DOWN, KEYS_DEBOUNCE_MS + 10 );
	CHECK( sv_v( "5.90V", true, false ) );
	drive( DOWN, 1500 );
	drive( UP, 3000 );
	CHECK( on_setvi() && sv_v( "5.90V", true, false ) && s_pe.active.mv == 5900 && !s_pe.targetPending );
	CHECK( s_pe.c.requests - s_pe.c.keepAlive == req && s_pe.c.hardResetTx == 0 );

	// Cancel while the save of an earlier edit is BUSY: the earlier value
	// shows and goes out, the cancelled one does not.
	g_own_9v();
	open_setvi();
	press();
	clicks( 2 ); // 9.20 V
	console_exec( "set 8 1.5" );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	n = stub_ntx;
	press(); // the save: BUSY
	press();
	turn( 5 );
	CHECK( sv_v( "9.70V", true, true ) );
	hold();
	CHECK( sv_v( "9.20V", true, false ) && stub_ntx == n );
	accept_and_ready();
	panel_step( stub_now );
	step();
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 5, 9200, 1500 ) );
	accept_and_ready();
	run( 3000 );
	CHECK( stub_ntx == n + 1 && s_pe.active.mv == 9200 );
	(void)take_text();

	// Fixed 5 V stays fixed 5 V.
	start_5v();
	open_setvi();
	n = stub_ntx;
	press();
	turn( 20 );
	hold();
	CHECK( sv_v( "5.00V", true, false ) );
	run( 3000 );
	CHECK( stub_ntx == n && s_pe.active.kind == CT_FIXED );

	// Limits: the limits and the flash record stay.
	fake_flash_reset();
	settings_init( &fake_flash_port );
	settings_t st;
	settings_load( &st );
	hold();
	open_limits();
	clicks( 2 ); // max V
	press();
	turn( -50 );
	hold();
	run( PANEL_SAVE_MS + 300 );
	CHECK( on_limits() && s_pe.user.maxMv == LIM_V_HI && fake_programs == 0 && fake_erases == 0 );
	char lo[VIEW_MAX + 1];
	view_volts( LIM_V_LO, lo );
	CHECK( limits_is( "off", lo, "21.00V", "5.00A", 2, false, "PPS 3.3-11.0V 3.00A" ) );
	settings_init( 0 );
	(void)take_text();
}

// ---------------------------------------------------------------- step 4d

// Source for the 4d tests: answers Requests (Accept, PS_RDY) and
// Get_PPS_Status (s_stMode); switch and knob through the real key layer.
static void drive( bool down, uint32_t ms )
{
	for ( uint32_t i = 0; i < ms; i++ )
	{
		int n = stub_ntx;
		step();
		key_ev_t ev;
		if ( keys_step( down, s_count, stub_now, &ev ) )
			panel_key( &ev, stub_now );
		panel_step( stub_now );
		settings_step( stub_now );
		for ( int k = n; k < stub_ntx; k++ )
			if ( !stub_tx[k].hardReset && pd_is_ctrl( stub_tx[k].header, PD_CTRL_GET_PPS_STATUS ) )
			{
				if ( s_nChk < 128 )
					s_chkMs[s_nChk] = stub_now;
				s_nChk++;
			}
		if ( s_pe.state == PE_WAIT_PPS_ST && stub_ntx > n )
		{
			static const uint32_t st[8][2] = { { ST_BENCH }, { ST_894 }, { ST_894CL }, { 0, 0 }, { 0, 0 },
				{ ST_VONLY }, { 0xffff8004u, 0x0000001au }, { ST_610CL } };
			if ( s_stMode == STM_NOTSUP )
				stub_rx_ctrl( PD_CTRL_NOT_SUPPORTED );
			else if ( s_stMode != STM_MUTE )
				give_pps_status( st[s_stMode][0], st[s_stMode][1] );
		}
		else if ( s_pe.state == PE_WAIT_ACCEPT && stub_ntx > n )
			stub_rx_ctrl( PD_CTRL_ACCEPT );
		else if ( s_pe.state == PE_WAIT_PS_RDY )
			stub_rx_ctrl( PD_CTRL_PS_RDY );
		if ( stub_ntx > 60 )
			stub_ntx = 0;
		stub_now++;
	}
}

// The bottom line of the Presets action list (centred at y 55).
static bool bottom_is( const char *t )
{
	gfx_init( &s_want );
	gfx_text( &s_want, centre_ink( t ), 55, t, true );
	return said( box_eq( 0, 54, 128, 64 ), "bottom line", t, 0 );
}

// Press on slot k (1-10) of the Presets list from slot 1: the action
// list, then press on Use.
static void use_slot( int k )
{
	open_item( "Presets" );
	clicks( k - 1 );
	press();
	press();
}

static void test_presets_panel( void )
{
	// D62 in the list: left on slot 1 goes to slot 10 (first slot 6).
	g_own_9v();
	open_item( "Presets" );
	CHECK( no_redraw() );
	clicks( -1 );
	clicks( -2 );
	CHECK( golden_eq( "presets-list-scrolled" ) );
	clicks( 2 ); // slot 10
	clicks( 1 ); // slot 1 (wrap), first slot 1
	clicks( 2 );
	CHECK( golden_eq( PPS_V_FLOOR_MV == 4000u ? "presets-list-f4000" : "presets-list" ) );
	// The action list: a turn moves between Use and Save (wrap), hold: the
	// list on the same slot.
	press();
	CHECK( golden_eq( "presets-actions" ) && no_redraw() );
	clicks( -1 );
	CHECK( golden_eq( "presets-actions-save" ) );
	clicks( -1 );
	CHECK( golden_eq( "presets-actions" ) );
	hold();
	CHECK( golden_eq( PPS_V_FLOOR_MV == 4000u ? "presets-list-f4000" : "presets-list" ) );
	hold();
	CHECK( on_home() && menu_is( "Presets" ) );

	// Use on slot 2 (4.20 V 1.00 A): one Request, then home.
	int n = stub_ntx;
	use_slot( 2 );
	CHECK( on_home() );
	pass();
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 4, 4200, 1000 ) );
	accept_and_ready();
	panel_step( stub_now );
	CHECK( state_is( "PPS OK", "4.20V", "1.00A" ) );

	// Save: the set point into an empty slot (6) and into an n/a slot (4);
	// back to the list on the same slot.
	open_item( "Presets" );
	clicks( 5 );
	press();
	clicks( 1 ); // Save
	press();
	CHECK( ctl_preset( 5 )->mv == 4200 && ctl_preset( 5 )->ma == 1000 );
	press(); // the list is on slot 6 again: its action list
	CHECK( bottom_is( "now 4.20V 1.00A" ) );
	hold();
	clicks( -2 ); // slot 4 (12.00 V, n/a)
	press();
	clicks( 1 );
	press();
	CHECK( ctl_preset( 3 )->mv == 4200 && !ctl_preset_na( 3 ) );
	hold();
	// At fixed 5 V: 5.00 V / 1.00 A.
	shell_set( "5v" );
	open_item( "Presets" );
	clicks( 6 ); // slot 7
	press();
	CHECK( bottom_is( "now 5.00V 1.00A" ) );
	clicks( 1 );
	press();
	CHECK( ctl_preset( 6 )->mv == 5000 && ctl_preset( 6 )->ma == 1000 );
	hold();
	CHECK( on_home() );

	// BUSY: the Use waits on the action list, then goes; then home.
	console_exec( "set 9 1.5" );
	pass();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	n = stub_ntx;
	use_slot( 2 );
	CHECK( !on_home() && stub_ntx == n );
	accept_and_ready();
	panel_step( stub_now );
	CHECK( on_home() && s_pe.targetPending && s_pe.target.mv == 4200 );
	pass();
	CHECK( last_tx()->obj[0] == pd_rdo_pps( 4, 4200, 1000 ) );
	accept_and_ready();
	(void)take_text();

	// Refusal texts: empty slot; the text ends after 3 s or at a turn or
	// press; no REFUSED on home.
	n = stub_ntx;
	use_slot( 8 );
	CHECK( bottom_is( "slot is empty" ) && stub_ntx == n );
	run( 3000u ); // the text shows to 2999 ms
	CHECK( bottom_is( "slot is empty" ) );
	run( 1 );
	CHECK( bottom_is( "now 4.20V 1.00A" ) );
	press();
	CHECK( bottom_is( "slot is empty" ) );
	// A click only ends it (no action): the pointer stays on Use; a hold
	// only ends it too.
	clicks( 1 );
	CHECK( bottom_is( "now 4.20V 1.00A" ) && on_heading( "Preset 8" ) );
	press(); // Use again
	CHECK( bottom_is( "slot is empty" ) );
	hold();
	CHECK( bottom_is( "now 4.20V 1.00A" ) && on_heading( "Preset 8" ) );
	press();
	CHECK( bottom_is( "slot is empty" ) );
	// Through the key layer: the hold that ends it does nothing else.
	keys_start();
	drive( DOWN, 1500 );
	drive( UP, 100 );
	CHECK( bottom_is( "now 4.20V 1.00A" ) && on_heading( "Preset 8" ) );
	hold();
	hold();
	CHECK( on_home() && state_is( "PPS OK", "4.20V", "1.00A" ) );
	// Range (12.00 V), current (slot 9: 9.00 V 3.00 A, above 2.75 A),
	// limits (golden), no PPS, rev 2.0, no caps.
	settings_t st = *settings_now();
	st.pre[8] = ( preset_t ){ 9000, 3000 };
	st.pre[3] = ( preset_t ){ 12000, 1000 }; // slot 4 got 4.20 V above
	settings_save( &st );
	use_slot( 4 );
	CHECK( bottom_is( "charger cannot do it" ) );
	holds( 3 ); // end the text, the list, home
	use_slot( 9 );
	CHECK( bottom_is( "charger cannot do it" ) && !s_pe.targetPending );
	hold();
	hold();
	start_caps( BENCH_PDO, 3 );
	use_slot( 3 );
	CHECK( bottom_is( "charger has no PPS" ) );
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0 );
	settings_init( 0 );
	step();
	give_caps( BENCH_PDO, 5, 0x5161u );
	step();
	accept_and_ready();
	stub_now += T_SENDER_RESPONSE_MS + 1;
	step();
	panel_begin();
	pass();
	use_slot( 3 );
	CHECK( bottom_is( "charger has no PPS" ) );
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0 );
	panel_begin();
	pass();
	use_slot( 3 );
	CHECK( bottom_is( "no charger yet" ) );
	(void)take_text();
}

static int pps_tx_count( void )
{
	int n = 0;
	for ( int i = 0; i < stub_ntx; i++ )
		if ( !stub_tx[i].hardReset && pd_is_ctrl( stub_tx[i].header, PD_CTRL_GET_PPS_STATUS ) )
			n++;
	return n;
}

// Opening Readback issues one check. Both-absent data hides "Show on home"
// and shows the sentence. Voltage-only data shows the row.
static void test_readback_open( void )
{
	const char *sentence = "No V/I measurement";
	g_own_9v();
	int n = pps_tx_count();
	open_item( "Readback" );
	pass();
	CHECK( pps_tx_count() == n + 1 && s_pe.state == PE_WAIT_PPS_ST );
	n = pps_tx_count();
	pass();
	CHECK( pps_tx_count() == n && s_pe.state == PE_WAIT_PPS_ST );

	give_pps_status( ST_BENCH );
	pass();
	gfx_init( &s_want );
	gfx_text( &s_want, centre_ink( sentence ), 12, sentence, true );
	CHECK( said( box_eq( 0, 12, 128, 20 ), "no measurement", sentence, 0 ) );
	gfx_init( &s_want );
	gfx_text( &s_want, T_LIST_X, t_list_y( 0 ), "Show", true );
	CHECK( !box_eq( T_LIST_X, t_list_y( 0 ), T_LIST_X + gfx_text_w( "Show" ), t_list_y( 0 ) + 8 ) );

	press(); // Check: another read
	pass();
	give_pps_status( ST_VONLY );
	pass();
	gfx_init( &s_want );
	t_row_pair( t_list_y( 0 ), "Show on home", "off", false, false, GFX_W );
	CHECK( said( box_eq( 0, t_list_y( 0 ), 128, t_list_y( 0 ) + 8 ), "Show on home", "off", 0 ) );
	(void)take_text();
}

static void test_readback_panel( void )
{
	// Result texts (D55): CL yes only after an OMF 1 reply.
	char r[3][VIEW_MAX + 1];
	pd_pps_status_t ps = { 447, 26, 0 };
	CHECK( view_check( CTL_RB_DATA, &ps, false, r ) == 3 && strcmp( r[0], "V: yes   I: yes" ) == 0 );
	CHECK( strcmp( r[1], "CL: flag only" ) == 0 && strcmp( r[2], "(not confirmed)" ) == 0 );
	CHECK( view_check( CTL_RB_DATA, &ps, true, r ) == 2 && strcmp( r[1], "CL: yes" ) == 0 );
	ps.iRaw = PPS_ST_I_NONE;
	CHECK( view_check( CTL_RB_DATA, &ps, false, r ) == 3 && strcmp( r[0], "V: yes   I: no" ) == 0 );
	CHECK( view_check( CTL_RB_NOT_CHECKED, &ps, false, r ) == 1 && strcmp( r[0], "not checked" ) == 0 );
	CHECK( view_check( CTL_RB_CHECKING, &ps, false, r ) == 1 && strcmp( r[0], "checking..." ) == 0 );
	CHECK( view_check( CTL_RB_NO_PPS, &ps, false, r ) == 1 && strcmp( r[0], "no PPS contract" ) == 0 );
	CHECK( view_check( CTL_RB_TIMEOUT, &ps, false, r ) == 1 && strcmp( r[0], "no answer" ) == 0 );
	CHECK( view_check( CTL_RB_NOT_SUP, &ps, false, r ) == 1 && strcmp( r[0], "not supported" ) == 0 );
	g_rbm_result( ST_894 );
	CHECK( !s_pe.ppsStClSeen );
	press();
	answer_check( ST_894CL );
	CHECK( s_pe.ppsStClSeen );
	CHECK( no_redraw() );

	// "Show on home" on: one check, saved in flash.
	g_own_9v();
	fake_flash_reset();
	settings_init( &fake_flash_port );
	settings_t st;
	settings_load( &st );
	keys_start();
	s_stMode = STM_DATA;
	s_nChk = 0;
	open_item( "Readback" );
	press();
	CHECK( ctl_readback_show() && s_pe.ppsStDue );
	drive( UP, 500 );
	CHECK( s_nChk == 2 && settings_state() == SET_SAVED ); // open, then "on" starts one more
	settings_init( &fake_flash_port );
	CHECK( settings_load( &st ) == SET_LOAD_OK && st.rbShow );
	settings_init( 0 );
	ctl_set_readback_show( true );
	// No poll on other screens.
	drive( UP, 3000 );
	CHECK( s_nChk == 2 );
	// Home: a check 1 s after the end of the last one; measured V and I
	// with the M tag.
	hold();
	s_nChk = 0;
	drive( UP, 5500 );
	CHECK( s_nChk == 6 ); // at once (the last end is old), then each 1002 ms
	for ( int i = 1; i < s_nChk; i++ )
		CHECK( s_chkMs[i] - s_chkMs[i - 1] >= 1001u && s_chkMs[i] - s_chkMs[i - 1] <= 1003u );
	CHECK( home_v( "8.94V" ) && state_is( "PPS OK", "9.00V", "1.50A" ) && m_tag() );
	// No flicker: the measured digits stay while the next check is open.
	panel_gfx()->dirty = 0;
	bool open = false, kept = true;
	for ( int i = 0; i < 3500; i++ )
	{
		drive( UP, 1 );
		if ( s_pe.state == PE_WAIT_PPS_ST )
		{
			open = true;
			kept = kept && home_v( "8.94V" );
		}
	}
	CHECK( open && kept && panel_gfx()->dirty == 0 );
	CHECK( m_tag() && !gfx_get( panel_gfx(), 65, is_full() ? 53 : 40 ) ); // M, no L
	CHECK( s_pe.c.hardResetTx == 0 && s_pe.c.softResetTx == 0 && s_pe.c.protocolErr == 0 );
	// CL replaces M.
	s_stMode = STM_CL;
	drive( UP, 1100 );
	CHECK( cl_tag() );
	// Old data after a new contract: the set point.
	s_stMode = STM_MUTE;
	console_exec( "set 8 1.5" );
	drive( UP, 30 );
	CHECK( s_pe.active.mv == 8000 && home_v( "8.00V" ) && home_i( "1.50A" ) );
	CHECK( !m_tag() && !cl_tag() );
	// 3 timeouts in a row: the poll stops.
	s_nChk = 0;
	drive( UP, 8000 );
	CHECK( s_nChk == 3 );
	// New capabilities: it starts again.
	s_stMode = STM_DATA;
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	drive( UP, 2000 );
	CHECK( s_nChk >= 4 && home_v( "8.94V" ) );
	// Not supported: one check, then none.
	s_stMode = STM_NOTSUP;
	s_nChk = 0;
	drive( UP, 5000 );
	CHECK( s_nChk == 1 && home_v( "8.00V" ) );
	// Check on the Readback screen starts it again; "on" again too.
	s_stMode = STM_BENCH;
	open_item( "Readback" );
	clicks( 1 );
	press();
	drive( UP, 100 );
	CHECK( s_nChk == 3 ); // open starts one, Check starts the next
	hold();
	drive( UP, 5000 ); // V and I both not given: the poll stops
	CHECK( s_nChk == 3 && home_v( "8.00V" ) );
	s_stMode = STM_VONLY;
	open_item( "Readback" );
	press(); // off
	press(); // on: one check
	hold();
	drive( UP, 2500 );
	CHECK( s_nChk >= 4 && home_v( "8.94V" ) && m_tag() );
	// The M tag sits in the home_i box. Compare the current digits only.
	gfx_init( &s_want );
	gfx_seg7( &s_want, 2, 27, "1.50A", true );
	CHECK( box_eq( 0, 22, 60, 49 ) );
	s_stMode = STM_IONLY;
	drive( UP, 2500 );
	CHECK( home_v( "8.00V" ) && m_tag() );
	gfx_init( &s_want );
	gfx_seg7( &s_want, 2, 27, "1.30A", true );
	CHECK( box_eq( 0, 22, 60, 49 ) );
	// "Show on home" off: no poll, the set point.
	s_stMode = STM_DATA;
	drive( UP, 1100 );
	CHECK( home_v( "8.94V" ) );
	ctl_set_readback_show( false );
	s_nChk = 0;
	drive( UP, 3000 );
	CHECK( s_nChk == 0 && home_v( "8.00V" ) );
	(void)take_text();
}

// 2x text. The box is the cell of the text.
static bool word2( uint8_t x, uint8_t y, const char *s )
{
	gfx_init( &s_want );
	gfx_text2( &s_want, x, y, s, true );
	return said( box_eq( x, y, (int)x + gfx_text2_w( s ), (int)y + 16 ), "splash word", s, 0 );
}

static bool px( int x, int y )
{
	return gfx_get( panel_gfx(), (uint8_t)x, (uint8_t)y );
}

// Splash (splash.md). The badge pixels are the reference outline and rings.
static void test_splash( void )
{
	attach_caps( BENCH_PDO, 5 );
	uint32_t t0 = stub_now;
	panel_init( t0, false );
	panel_step( t0 );
	CHECK( !on_home() && !px( 12, 6 ) ); // t = 0: no outline yet

	stub_now = t0 + 40;
	panel_step( stub_now );
	CHECK( px( 12, 6 ) && !px( 37, 6 ) && !px( 11, 7 ) ); // top edge only

	stub_now = t0 + 520;
	panel_step( stub_now );
	CHECK( px( 11, 7 ) && px( 52, 14 ) && !px( 58, 20 ) ); // outline done, first jack open
	CHECK( !px( 76, 14 ) ); // the second jack has not started

	stub_now = t0 + 1600;
	panel_step( stub_now );
	panel_gfx()->dirty = 0;
	stub_now = t0 + 2000; // the finished badge stays
	panel_step( stub_now );
	CHECK( panel_gfx()->dirty == 0 );
	CHECK( !on_home() && !px( 4, 1 ) );
	CHECK( px( 12, 6 ) && px( 11, 7 ) && px( 116, 7 ) && px( 10, 55 ) && px( 12, 57 ) );
	CHECK( px( 52, 14 ) && px( 52, 18 ) && !px( 52, 20 ) && px( 58, 20 ) );
	CHECK( px( 76, 14 ) && px( 76, 18 ) && !px( 76, 20 ) );
	CHECK( word2( 22, 34, "BenchPD" ) );
	turn( 3 );
	press(); // a key in the splash must not open a menu

	stub_now = t0 + PANEL_SPLASH_MS;
	panel_step( stub_now );
	CHECK( on_home() && menu_is( "Scan charger" ) && home_v( "5.00V" ) && home_i( "1.00A" ) );
	stub_now = t0 + PANEL_SPLASH_MS + PANEL_ROW_MS - 1;
	panel_step( stub_now );
	CHECK( !is_full() && menu_is( "Scan charger" ) ); // the 5 s start at home
	stub_now = t0 + PANEL_SPLASH_MS + PANEL_ROW_MS;
	panel_step( stub_now );
	CHECK( is_full() );

	// Knob held: Developer Mode, then home. The 5 s start at that home.
	attach_caps( BENCH_PDO, 5 );
	t0 = stub_now;
	panel_init( t0, true );
	stub_now = t0 + PANEL_SPLASH_MS - 1;
	panel_step( stub_now );
	CHECK( !on_home() && word2( 22, 34, "BenchPD" ) && px( 12, 6 ) );
	stub_now = t0 + PANEL_SPLASH_MS;
	panel_step( stub_now );
	CHECK( !on_home() && !px( 12, 6 ) );
	CHECK( word2( 10, 12, "Developer" ) && word2( 40, 36, "Mode" ) );
	turn( 2 );
	press();
	CHECK( !on_home() && word2( 10, 12, "Developer" ) );
	stub_now = t0 + PANEL_SPLASH_MS + PANEL_DEV_MS;
	panel_step( stub_now );
	CHECK( on_home() && !is_full() && menu_is( "Scan charger" ) && home_v( "5.00V" ) );
	stub_now = t0 + PANEL_SPLASH_MS + PANEL_DEV_MS + PANEL_ROW_MS - 1;
	panel_step( stub_now );
	CHECK( !is_full() && menu_is( "Scan charger" ) );
	stub_now = t0 + PANEL_SPLASH_MS + PANEL_DEV_MS + PANEL_ROW_MS;
	panel_step( stub_now );
	CHECK( is_full() );
	(void)take_text();
}

// Dim (D57).
static void test_dim( void )
{
	start_5v();
	keys_start();
	uint32_t t0 = stub_now; // home is up: the row and dim timers start here
	drive( UP, PANEL_DIM_MS ); // passes to t0 + 59999 ms
	CHECK( !panel_dim() && stub_now == t0 + PANEL_DIM_MS );
	drive( UP, 1 ); // t0 + 60000 ms
	CHECK( panel_dim() );
	// The first press only wakes: it opens nothing.
	drive( DOWN, 100 );
	drive( UP, 100 );
	CHECK( !panel_dim() && on_home() && menu_is( "Scan charger" ) );
	knob( 1 ); // the next turn acts
	drive( UP, 100 );
	CHECK( menu_is( "Set V/I" ) );
	// A held switch holds it off (a hold on home does nothing).
	drive( DOWN, PANEL_DIM_MS + 5000 );
	CHECK( !panel_dim() && on_home() && menu_is( "Set V/I" ) );
	drive( UP, PANEL_DIM_MS - 100 );
	CHECK( !panel_dim() );
	drive( UP, 200 );
	CHECK( panel_dim() );
	// A short press while dimmed opens nothing.
	drive( DOWN, 100 );
	drive( UP, 100 );
	CHECK( !panel_dim() && on_home() && menu_is( "Set V/I" ) );
	// A Hard Reset wakes it.
	drive( UP, PANEL_DIM_MS );
	CHECK( panel_dim() );
	stub_hardResets = 1;
	drive( UP, 1 );
	CHECK( !panel_dim() );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	drive( UP, PANEL_DIM_MS + 100 );
	CHECK( panel_dim() && s_pe.active.kind == CT_FIXED );
	// A Reject of a shell set point wakes it.
	console_exec( "set 9 1.5" );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	stub_rx_ctrl( PD_CTRL_REJECT );
	step();
	panel_step( stub_now );
	CHECK( s_pe.c.reject == 1 && !panel_dim() );
	(void)take_text();

	// REFUSED on home after a BUSY retry wakes it: a Set V/I save waits
	// (BUSY) while the display dims; then the user limits refuse it.
	start_5v();
	keys_start();
	open_setvi();
	press();
	clicks( 1 ); // 5.10 V
	console_exec( "set 9 1.5" );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	for ( uint32_t i = 0; i < PANEL_DIM_MS + 10; i++ ) // no PD steps: BUSY
	{
		panel_step( stub_now );
		stub_now++;
	}
	CHECK( panel_dim() && s_pe.state == PE_WAIT_ACCEPT );
	console_exec( "limit 6 12 2" );
	console_exec( "limit on" );
	stub_rx_ctrl( PD_CTRL_ACCEPT );
	step();
	stub_rx_ctrl( PD_CTRL_PS_RDY );
	step();
	panel_step( stub_now );
	panel_step( stub_now );
	CHECK( !panel_dim() );
	hold();
	CHECK( on_home() && state_is( "REFUSED", "9.00V", "1.50A" ) );
	(void)take_text();
}

// Home menu row hide and the full-screen home (D58).
static void test_row_hide( void )
{
	// At boot the row shows, then hides after 5 s: full home.
	start_5v();
	keys_start();
	drive( UP, PANEL_ROW_MS ); // passes to t0 + 4999 ms
	CHECK( !is_full() && menu_is( "Scan charger" ) );
	drive( UP, 1 );
	CHECK( is_full() && golden_eq( PPS_V_FLOOR_MV == 4000u ? "home-full-5v-fixed" : "home-full-5v-fixed-f0" ) );
	CHECK( no_redraw() );
	// The first press only shows the row: it opens nothing.
	drive( DOWN, 100 );
	drive( UP, 100 );
	CHECK( !is_full() && on_home() && menu_is( "Scan charger" ) );
	knob( 1 ); // the next turn acts
	drive( UP, 100 );
	CHECK( menu_is( "Set V/I" ) );
	// A short press while hidden opens nothing; the 5 s start again.
	drive( UP, PANEL_ROW_MS );
	CHECK( is_full() );
	drive( DOWN, 100 );
	drive( UP, PANEL_ROW_MS - 200 );
	CHECK( !is_full() && on_home() && menu_is( "Set V/I" ) );
	drive( UP, 300 ); // 5 s after the release (and the 20 ms debounce)
	CHECK( is_full() );
	// Another screen: no hide there; back home: the row shows for 5 s.
	drive( DOWN, 100 );
	drive( UP, 100 );
	drive( DOWN, 100 ); // open Set V/I
	drive( UP, 2 * PANEL_ROW_MS );
	CHECK( on_setvi() );
	drive( DOWN, 1000 ); // home
	drive( UP, PANEL_ROW_MS - 100 );
	CHECK( on_home() && !is_full() && menu_is( "Set V/I" ) );
	drive( UP, 200 );
	CHECK( is_full() );
	// Dimmed and hidden: one press wakes and shows the row.
	drive( UP, PANEL_DIM_MS );
	CHECK( panel_dim() && is_full() );
	drive( DOWN, 100 );
	drive( UP, 100 );
	CHECK( !panel_dim() && !is_full() && on_home() && menu_is( "Set V/I" ) );
	// A wake event (Hard Reset) does not show the row.
	drive( UP, PANEL_DIM_MS );
	CHECK( panel_dim() && is_full() );
	stub_hardResets = 1;
	drive( UP, 1 );
	CHECK( !panel_dim() && is_full() );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	drive( UP, 100 );
	(void)take_text();

	// Use of a preset goes home with the row shown.
	g_own_9v();
	keys_start();
	open_item( "Presets" );
	clicks( 1 );
	press();
	press();
	CHECK( on_home() && !is_full() );
	drive( UP, PANEL_ROW_MS + 1 );
	CHECK( is_full() && s_pe.active.mv == 4200 );
	(void)take_text();
}

// Review fixes of step 4d (panel).
static void test_review_4d_panel( void )
{
	// 1. A refusal text stays after the release of the press that gave it,
	// for 3 s.
	g_own_9v();
	keys_start();
	open_item( "Presets" );
	clicks( 3 ); // slot 4 (12.00 V)
	press();     // its action list
	drive( DOWN, 600 ); // press on Use: refused at the release
	CHECK( bottom_is( "now 9.00V 1.50A" ) );
	drive( UP, 100 );
	CHECK( bottom_is( "charger cannot do it" ) );
	drive( UP, 2800 ); // about 2880 ms after the refusal
	CHECK( bottom_is( "charger cannot do it" ) );
	drive( UP, 200 );
	CHECK( bottom_is( "now 9.00V 1.50A" ) );
	// The next press ends it and does nothing else (no new Use).
	drive( DOWN, 100 );
	drive( UP, 100 );
	CHECK( bottom_is( "charger cannot do it" ) );
	drive( DOWN, 100 );
	drive( UP, 100 );
	CHECK( bottom_is( "now 9.00V 1.50A" ) && on_heading( "Preset 4" ) );
	drive( DOWN, 100 ); // Use again: the pointer stayed on Use
	drive( UP, 100 );
	CHECK( bottom_is( "charger cannot do it" ) );
	// A hold ends it: not back to the list, also not at the release.
	drive( DOWN, 1500 );
	drive( UP, 100 );
	CHECK( bottom_is( "now 9.00V 1.50A" ) && on_heading( "Preset 4" ) );
	// A turn ends it (D64): the rest of that turn moves nothing.
	drive( DOWN, 100 );
	drive( UP, 100 );
	CHECK( bottom_is( "charger cannot do it" ) );
	for ( int i = 0; i < 5; i++ )
	{
		knob( 1 );
		drive( UP, 100 );
	}
	CHECK( bottom_is( "now 9.00V 1.50A" ) && on_heading( "Preset 4" ) );
	drive( DOWN, 100 ); // the pointer stayed on Use
	drive( UP, 100 );
	CHECK( bottom_is( "charger cannot do it" ) );
	drive( UP, 3000 );
	knob( 1 ); // a new turn: Save
	drive( UP, 10 );
	CHECK( bottom_is( "now 9.00V 1.50A" ) );
	drive( DOWN, 100 );
	drive( UP, 100 );
	CHECK( ctl_preset( 3 )->mv == 9000 );
	(void)take_text();

	// 2. A shell "readback check" or "readback on" starts a stopped home
	// poll again, as the panel Check does (D56, D59).
	g_own_9v();
	keys_start();
	s_stMode = STM_NOTSUP;
	console_exec( "readback on" );
	s_nChk = 0;
	drive( UP, 5000 );
	CHECK( s_nChk == 1 ); // not supported: the poll stops
	s_stMode = STM_DATA;
	console_exec( "readback check" );
	drive( UP, 3500 );
	CHECK( s_nChk >= 4 );
	s_stMode = STM_NOTSUP;
	drive( UP, 3000 );
	int n = s_nChk;
	drive( UP, 3000 );
	CHECK( s_nChk == n ); // stopped again
	s_stMode = STM_DATA;
	console_exec( "readback off" );
	console_exec( "readback on" );
	drive( UP, 3500 );
	CHECK( s_nChk >= n + 3 );
	ctl_set_readback_show( false );
	(void)take_text();

	// 3. A measured voltage above 65.5 V (0xFFFE x 20 mV) does not wrap.
	g_own_9v();
	console_exec( "readback on" );
	pass();
	stub_now += 14;
	give_pps_status( 0xfffe8004u, 0x0000001au );
	pass();
	CHECK( home_v( "65.53V" ) );
	ctl_set_readback_show( false );
	(void)take_text();
}

static uint32_t requests( void ) // Requests with no keep-alive
{
	return s_pe.c.requests - s_pe.c.keepAlive;
}

static bool contract( uint16_t mv, uint16_t ma )
{
	return s_pe.active.kind == CT_PPS && s_pe.active.mv == mv && s_pe.active.ma == ma && !s_pe.targetPending;
}

// PPS 9.00 V 1.50 A, Set V/I open, edit of V (row 0) or I (row 1).
static void edit_at_9v( int row )
{
	g_own_9v();
	keys_start();
	open_setvi();
	clicks( row );
	press();
}

// A Set V/I save sends only the edited field; the other one is the value in
// force at the save (D69). The screen shows that value during the edit.
static void test_edit_fields( void )
{
	// Shell "set" during an I edit: its voltage stays.
	edit_at_9v( 1 );
	console_exec( "set 5 1.5" );
	drive( UP, 100 );
	CHECK( contract( 5000, 1500 ) && sv_v( "5.00V", false, true ) && sv_i( "1.50A", true, true ) );
	uint32_t n = requests();
	clicks( 1 );
	press();
	drive( UP, 100 );
	CHECK( contract( 5000, 1550 ) && requests() == n + 1 );

	// Shell "set" during a V edit: its current stays. The same with the 3 s
	// send.
	edit_at_9v( 0 );
	clicks( 5 );
	console_exec( "set 8 2" );
	drive( UP, 100 );
	CHECK( sv_v( "9.50V", true, true ) && sv_i( "2.00A", false, true ) );
	drive( UP, PANEL_SAVE_MS );
	CHECK( contract( 9500, 2000 ) );

	// "5v" during an I edit: the voltage in force is the start value (D2).
	edit_at_9v( 1 );
	clicks( 1 );
	console_exec( "5v" );
	drive( UP, 100 );
	CHECK( s_pe.active.kind == CT_FIXED && sv_v( "5.00V", false, true ) && sv_i( "1.55A", true, true ) );
	press();
	drive( UP, 100 );
	CHECK( contract( 5000, 1550 ) );

	// A preset during a V edit: its current stays (slot 2: 4.20 V 1.00 A).
	edit_at_9v( 0 );
	console_exec( "preset use 2" );
	drive( UP, 100 );
	CHECK( contract( 4200, 1000 ) && sv_v( "9.00V", true, true ) && sv_i( "1.00A", false, true ) );
	clicks( 1 );
	press();
	drive( UP, 100 );
	CHECK( contract( 9100, 1000 ) );

	// The edited value equals its start value: nothing is sent, and the other
	// set point stays.
	edit_at_9v( 0 );
	clicks( 2 );
	console_exec( "set 5 2" );
	drive( UP, 100 );
	clicks( -2 );
	n = requests();
	press();
	drive( UP, 3000 );
	CHECK( contract( 5000, 2000 ) && requests() == n && sv_v( "5.00V", true, false ) );
	// A cancel too.
	edit_at_9v( 1 );
	clicks( 3 );
	console_exec( "set 5 2" );
	drive( UP, 100 );
	n = requests();
	hold();
	drive( UP, 3000 );
	CHECK( contract( 5000, 2000 ) && requests() == n && sv_i( "2.00A", true, false ) );

	// Limits changed during a V edit: the current that they cut stays.
	edit_at_9v( 0 );
	clicks( 5 );
	console_exec( "limit 4 12 1.2" );
	console_exec( "limit on" );
	drive( UP, 100 );
	CHECK( contract( 9000, 1200 ) && sv_i( "1.20A", false, true ) );
	press();
	drive( UP, 100 );
	CHECK( contract( 9500, 1200 ) );
	// Limits that do not allow the edited voltage: refused, as "set".
	edit_at_9v( 0 );
	clicks( 5 );
	console_exec( "limit 4 9.2 2" );
	console_exec( "limit on" );
	drive( UP, 100 );
	n = requests();
	press();
	drive( UP, 100 );
	CHECK( contract( 9000, 1500 ) && requests() == n );
	hold();
	CHECK( state_is( "REFUSED", "9.00V", "1.50A" ) );

	// The voltage needs a lower current: cut (D3). Back down: not raised.
	start_5v();
	shell_set( "set 5.9 3" );
	keys_start();
	open_setvi();
	press();
	clicks( 1 );
	CHECK( sv_i( "2.75A", false, true ) );
	press();
	drive( UP, 100 );
	CHECK( contract( 6000, 2750 ) );
	press();
	clicks( -1 );
	press();
	drive( UP, 100 );
	CHECK( contract( 5900, 2750 ) );
	// The edited current is too high at the voltage in force now: refused.
	shell_set( "set 5 2.75" );
	clicks( 1 );
	press();
	clicks( 3 ); // 2.90 A
	console_exec( "set 9 1.5" );
	drive( UP, 100 );
	CHECK( contract( 9000, 1500 ) && sv_v( "9.00V", false, true ) && sv_i( "2.90A", true, true ) );
	n = requests();
	press();
	drive( UP, 100 );
	CHECK( contract( 9000, 1500 ) && requests() == n );

	// BUSY retry: both saved fields wait, then go out in one Request. The
	// voltage save takes the current of the shell "set" that was in progress.
	edit_at_9v( 0 );
	clicks( 1 ); // 9.10 V
	console_exec( "set 5 2" );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	press(); // the save: BUSY
	CHECK( sv_v( "9.10V", true, false ) && sv_i( "2.00A", false, false ) );
	clicks( 1 );
	press();
	clicks( 2 ); // 2.10 A
	press();     // BUSY
	CHECK( sv_v( "9.10V", false, false ) && sv_i( "2.10A", true, false ) );
	n = requests();
	accept_and_ready();
	CHECK( s_pe.active.mv == 5000 );
	drive( UP, 100 );
	CHECK( contract( 9100, 2100 ) && requests() == n + 1 );

	// A shell "set" in the pass of the press that opens the edit: the edit
	// starts with the new value (review item 7).
	g_own_9v();
	keys_start();
	open_setvi();
	console_exec( "set 8 1.5" );
	press();
	CHECK( sv_v( "8.00V", true, true ) );
	drive( UP, 100 );
	n = requests();
	press();
	drive( UP, 100 );
	CHECK( contract( 8000, 1500 ) && requests() == n );
	(void)take_text();
}

// The first turn or press on a dimmed display or with the home row hidden
// only wakes or shows the row, and the rest of that gesture does nothing
// (D57, D58, D64).
static void test_wake( void )
{
	// Hidden row, not dimmed: a turn shows the row. Its other clicks are
	// dropped until a gap of 250 ms.
	start_5v();
	hide();
	CHECK( is_full() && !panel_dim() );
	knob( 3 );
	drive( UP, 1 );
	CHECK( !is_full() && menu_is( "Scan charger" ) );
	for ( int i = 0; i < 10; i++ )
	{
		drive( UP, PANEL_TURN_GAP_MS - 2 );
		knob( 1 );
		drive( UP, 1 ); // 249 ms after the last click
		CHECK( menu_is( "Scan charger" ) );
	}
	drive( UP, PANEL_TURN_GAP_MS - 1 );
	CHECK( menu_is( "Scan charger" ) );
	knob( 1 );
	drive( UP, 1 ); // 250 ms: a new turn
	CHECK( menu_is( "Set V/I" ) );
	knob( 1 );
	drive( UP, 1 ); // its next click has no wait
	CHECK( menu_is( "Limits" ) );
	// A press in the 250 ms after such a turn is a new gesture: it acts.
	drive( UP, PANEL_ROW_MS + 1 );
	CHECK( is_full() );
	knob( -1 );
	drive( UP, 10 );
	CHECK( menu_is( "Limits" ) );
	drive( DOWN, 60 );
	drive( UP, 40 );
	CHECK( on_limits() );
	// The press ended the dropped turn: a click now acts, also within the
	// 250 ms.
	char lo[VIEW_MAX + 1];
	view_volts( LIM_V_LO, lo );
	knob( 1 );
	drive( UP, 10 );
	CHECK( limits_is( "off", lo, "21.00V", "5.00A", 1, false, "PPS 3.3-11.0V 3.00A" ) );
	knob( -1 );
	drive( UP, 10 );

	// Dimmed on a list (no menu row): a turn only wakes.
	drive( UP, PANEL_DIM_MS + 1 );
	CHECK( panel_dim() && on_limits() );
	int n = stub_ntx;
	for ( int i = 0; i < 5; i++ )
	{
		knob( 1 );
		drive( UP, 100 );
		CHECK( !panel_dim() );
	}
	CHECK( limits_is( "off", lo, "21.00V", "5.00A", 0, false, "PPS 3.3-11.0V 3.00A" ) );
	drive( UP, 1000 ); // no later event
	CHECK( limits_is( "off", lo, "21.00V", "5.00A", 0, false, "PPS 3.3-11.0V 3.00A" ) );
	knob( 1 );
	drive( UP, 10 );
	CHECK( limits_is( "off", lo, "21.00V", "5.00A", 1, false, "PPS 3.3-11.0V 3.00A" ) );

	// Dimmed on a list: a press only wakes (no edit). Turns while it is
	// down do nothing. A turn right after the release acts.
	drive( UP, PANEL_DIM_MS + 1 );
	CHECK( panel_dim() );
	drive( DOWN, KEYS_SAMPLE_MS );
	CHECK( !panel_dim() ); // at the press, not at the release
	knob( 1 );
	drive( DOWN, 100 );
	drive( UP, 30 );
	CHECK( limits_is( "off", lo, "21.00V", "5.00A", 1, false, "PPS 3.3-11.0V 3.00A" ) );
	knob( 1 );
	drive( UP, 10 );
	CHECK( limits_is( "off", lo, "21.00V", "5.00A", 2, false, "PPS 3.3-11.0V 3.00A" ) );
	// A hold only wakes too (not home), also at its release.
	drive( UP, PANEL_DIM_MS + 1 );
	CHECK( panel_dim() );
	drive( DOWN, 1500 );
	drive( UP, 100 );
	CHECK( !panel_dim() && on_limits() );
	// A bounce of the contact at the start of the wake press is not a
	// release: the press still does nothing.
	drive( UP, PANEL_DIM_MS + 1 );
	CHECK( panel_dim() );
	drive( DOWN, 6 );
	drive( UP, 6 );
	drive( DOWN, 100 );
	drive( UP, 100 );
	CHECK( !panel_dim() && limits_is( "off", lo, "21.00V", "5.00A", 2, false, "PPS 3.3-11.0V 3.00A" ) );
	CHECK( stub_ntx == n );

	// Dimmed and hidden: one turn wakes and shows the row, no menu move.
	drive( DOWN, 1000 );
	drive( UP, PANEL_DIM_MS + 100 );
	CHECK( on_home() && panel_dim() && is_full() );
	knob( -2 );
	drive( UP, 100 );
	CHECK( !panel_dim() && !is_full() && menu_is( "Limits" ) );
	(void)take_text();
}

// A press on a scan row requests that profile. Limits refuse the row.
// The note stays until a press, and the list stays open.
static void test_scan_pick( void )
{
	g_scan_own();
	clicks( 1 ); // fixed 9 V / 3 A
	int n = stub_ntx;
	press();
	CHECK( scan_pop_is( "PD profile was set to", "9.00V / 3.00A" ) );
	CHECK( s_pe.target.kind == CT_FIXED && s_pe.target.pos == 2 && s_pe.target.mv == 9000 && s_pe.target.ma == 3000 );
	CHECK( s_pe.targetPending && s_pe.pinPos == 2 );
	clicks( 1 ); // a turn does not close the note and does not move the row
	CHECK( scan_pop_is( "PD profile was set to", "9.00V / 3.00A" ) );
	pass();
	CHECK( s_pe.state == PE_WAIT_ACCEPT && stub_ntx == n + 1 );
	accept_and_ready();
	panel_step( stub_now );
	CHECK( s_pe.active.kind == CT_FIXED && s_pe.active.pos == 2 && s_pe.active.mv == 9000 && s_pe.active.ma == 3000 );
	press();
	CHECK( scan_list_is( OWN_ROWS, 5, 1, 0 ) && !on_home() );

	// The same row again: no Request and no note.
	n = stub_ntx;
	press();
	pass();
	CHECK( scan_list_is( OWN_ROWS, 5, 1, 0 ) && stub_ntx == n && !s_pe.targetPending );

	// A later scan keeps this fixed PDO.
	s_srcPdo = BENCH_PDO;
	s_srcN = 5;
	s_srcMute = s_srcNotSup = false;
	src_run( 4000 );
	CHECK( s_pe.active.kind == CT_FIXED && s_pe.active.mv == 9000 && s_pe.active.pos == 2 && s_pe.pinPos == 2 );

	// PPS row: that APDO's minimum and its current, not the lower APDO.
	clicks( 3 ); // row 5: 3.3-11 V / 2.75 A
	press();
	char vi[24];
	snprintf( vi, sizeof vi, "%u.%02uV / 2.75A", (unsigned)( MIN_MV / 1000u ), (unsigned)( ( MIN_MV % 1000u ) / 10u ) );
	CHECK( scan_pop_is( "PD profile was set to", vi ) );
	CHECK( s_pe.target.kind == CT_PPS && s_pe.target.pos == 5 && s_pe.target.mv == MIN_MV && s_pe.target.ma == 2750 );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	CHECK( s_pe.active.pos == 5 && s_pe.active.mv == MIN_MV && s_pe.active.ma == 2750 && RDO_POS( s_pe.active.rdo ) == 5 );
	press();
	CHECK( scan_list_is( OWN_ROWS, 5, 4, 1 ) );
	src_run( 4000 );
	CHECK( s_pe.active.kind == CT_PPS && s_pe.active.pos == 5 && s_pe.active.mv == MIN_MV );

	// Current above max I refuses the whole fixed row. Voltage is inside.
	g_scan_own();
	shell_limits( "5 21 2", true );
	clicks( 1 );
	n = stub_ntx;
	press();
	pass();
	CHECK( scan_pop_is( "", "outside user limits" ) && stub_ntx == n && s_pe.active.mv == 5000 );
	press();
	CHECK( scan_list_is( OWN_ROWS, 5, 1, 0 ) );

	// 12 V is above max V. 9 V / 3 A is exactly on the limits: it is sent.
	g_scan_own();
	shell_limits( "5 9 3", true );
	clicks( 2 );
	n = stub_ntx;
	press();
	pass();
	CHECK( scan_pop_is( "", "outside user limits" ) && stub_ntx == n );
	press();
	clicks( -1 );
	press();
	CHECK( scan_pop_is( "PD profile was set to", "9.00V / 3.00A" ) );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	CHECK( s_pe.active.mv == 9000 && s_pe.active.ma == 3000 );
	press();

	// A PPS minimum below min V refuses the row.
	g_scan_own();
	shell_limits( "5 21 5", true );
	clicks( 3 );
	n = stub_ntx;
	press();
	pass();
	CHECK( scan_pop_is( "", "outside user limits" ) && stub_ntx == n && s_pe.active.kind == CT_FIXED );
	press();
	CHECK( scan_list_is( OWN_ROWS, 5, 3, 0 ) );

	// Home shows the fixed profile, not the 5 V start value.
	g_scan_own();
	clicks( 1 );
	press();
	pass();
	accept_and_ready();
	panel_step( stub_now );
	hold();
	CHECK( on_home() && state_is( "9V fixed", "9.00V", "3.00A" ) && home_v( "9.00V" ) && home_i( "3.00A" ) );
	(void)take_text();
}

// Notes, a row the charger refuses, and a row this firmware does not request.
static void test_scan_notes( void )
{
	// A hold closes the note and goes home. The request already accepted
	// by the policy still completes.
	g_scan_own();
	clicks( 1 );
	press();
	CHECK( scan_pop_is( "PD profile was set to", "9.00V / 3.00A" ) );
	hold();
	CHECK( on_home() );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	CHECK( state_is( "9V fixed", "9.00V", "3.00A" ) && home_v( "9.00V" ) && home_i( "3.00A" ) );

	// ok closes the note and does not send again.
	g_scan_own();
	clicks( 2 );
	press();
	pass();
	accept_and_ready();
	panel_step( stub_now );
	int n = stub_ntx;
	press();
	pass();
	CHECK( stub_ntx == n && scan_list_is( OWN_ROWS, 5, 2, 0 ) && s_pe.active.mv == 12000 );

	// The charger Rejects the 3.3 V PPS request. The note stays until ok.
	// Home is the previous fixed 5 V contract, not 3.3 V.
	g_scan_own();
	clicks( 4 );
	press();
	char vi[24];
	snprintf( vi, sizeof vi, "%u.%02uV / 2.75A", (unsigned)( MIN_MV / 1000u ), (unsigned)( ( MIN_MV % 1000u ) / 10u ) );
	CHECK( scan_pop_is( "PD profile was set to", vi ) );
	pass();
	stub_rx_ctrl( PD_CTRL_REJECT );
	step();
	panel_step( stub_now );
	CHECK( scan_pop_is( "PD profile was set to", vi ) );
	CHECK( s_pe.active.kind == CT_FIXED && s_pe.active.mv == 5000 && !s_pe.targetPending );
	press();
	hold();
	CHECK( on_home() && state_is( "5V fixed", "5.00V", "3.00A" ) && home_v( "5.00V" ) && home_i( "1.00A" ) );

	// A battery row is not requested. The note names that, and ok returns
	// to the list.
	uint32_t pdo[6];
	for ( int i = 0; i < 5; i++ )
		pdo[i] = BENCH_PDO[i];
	pdo[5] = 0x40000000u;
	g_scan_own();
	give_caps( pdo, 6, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	clicks( 5 );
	n = stub_ntx;
	press();
	pass();
	CHECK( scan_pop_is( "", "charger cannot do it" ) && stub_ntx == n && s_pe.active.mv == 5000 );
	press();
	CHECK( on_scan() && !on_home() );

	// A Hard Reset drops a fixed profile above 5 V. Home shows the 5 V
	// start value, then the new 5 V contract. The old 9 V does not remain.
	g_scan_own();
	clicks( 1 );
	press();
	pass();
	accept_and_ready();
	panel_step( stub_now );
	hold();
	CHECK( home_v( "9.00V" ) && home_i( "3.00A" ) );
	stub_hardResets = 1;
	pass();
	CHECK( state_is( "waiting", "", "" ) && home_v( "5.00V" ) && home_i( "1.00A" ) );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	pass();
	accept_and_ready();
	panel_step( stub_now );
	CHECK( state_is( "5V fixed", "5.00V", "3.00A" ) && home_v( "5.00V" ) && home_i( "1.00A" ) );
	(void)take_text();
}

// Readback with no PPS contract: the screen says so and sends nothing.
static void test_readback_fixed( void )
{
	start_5v();
	int n = stub_ntx;
	open_item( "Readback" );
	pass();
	CHECK( stub_ntx == n && s_pe.state == PE_READY );
	gfx_init( &s_want );
	gfx_text( &s_want, centre_ink( "no PPS contract" ), 46, "no PPS contract", true );
	CHECK( said( box_eq( 0, 46, 128, 53 ), "readback fixed", "no PPS contract", 0 ) );
	(void)take_text();
}

int main( void )
{
	test_view();
	test_view_4c();
	test_golden_files();
	test_goldens();
	test_home_menu();
	test_setvi_list();
	test_setvi_edit();
	test_setvi_commit();
	test_gap();
	test_limits();
	test_scan_list();
	test_scan_pick();
	test_scan_notes();
	test_scan_status();
	test_scan_rescan();
	test_review_panel();
	test_keys_model_a();
	test_press_save();
	test_edit_cancel();
	test_edit_fields();
	test_presets_panel();
	test_readback_open();
	test_readback_fixed();
	test_readback_panel();
	test_splash();
	test_dim();
	test_row_hide();
	test_wake();
	test_review_4d_panel();
	return test_summary();
}
