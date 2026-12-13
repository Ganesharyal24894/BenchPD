// Control panel. See panel.h.
//
// Screens (page = 8 pixel rows):
// - Home: contract state, set voltage and current (scale 2), charger
//   range, menu (2 rows, cursor row inverted).
// - Set V/I: title, voltage and current (scale 2, the selected value
//   inverted), charger range, hint.
// - Scan charger: title, then one PDO per page.
// Keys (control panel D1): in the menus a short press moves the cursor, a
// long fwd opens the item, a long back goes home. In Set V/I one key steps
// the value (short press or hold), both keys switch V and I, both keys
// held go home.

#include <stdbool.h>
#include <string.h>

#include "app/ctl.h"
#include "app/panel.h"
#include "app/view.h"
#include "pd/pps_limits.h"

#define SCR_HOME  0
#define SCR_SETVI 1
#define SCR_SCAN  2

#define SCAN_ASK     0 // ctl_scan() not accepted yet (BUSY: try again)
#define SCAN_WAIT    1 // accepted: show srcCapResult
#define SCAN_NO_CAPS 2 // ctl_scan() gave PE_REQ_NO_CAPS (try again)

// Set V/I start value with no PPS set point (D2).
#define START_MV 5000u
#define START_MA PPS_MIN_MA

static void scan_open( uint32_t now );
static void setvi_open( uint32_t now );

typedef struct
{
	const char *label;
	void ( *open )( uint32_t now );
} menu_item_t;

#ifdef PANEL_TEST_ITEM
// Host test build only (test_panel.c): one more item.
void panel_test_open( uint32_t now );
#endif

// Adding an item is one line here and one open function.
static const menu_item_t s_menu[] = {
	{ "Scan charger", scan_open },
	{ "Set V/I", setvi_open },
#ifdef PANEL_TEST_ITEM
	{ "Test item", panel_test_open },
#endif
};
#define MENU_N ( sizeof( s_menu ) / sizeof( s_menu[0] ) )

static gfx_t s_g;
static uint8_t s_screen;
static uint8_t s_cursor;

static uint16_t s_mv;        // set point shown and edited
static uint16_t s_ma;
static bool s_selI;          // Set V/I: current selected
static bool s_commitPending; // a change is not sent yet (open edit)
static uint32_t s_changeMs;  // time of the last change
static int s_lastResult;     // result of the last commit (PE_REQ_*)
static uint32_t s_resActive; // contract RDO at that commit
static uint32_t s_resTarget; // target RDO at that commit
static uint32_t s_resCaps;   // Source_Capabilities count at that commit
static bool s_dropHold;      // Set V/I: drop the repeats of the opening hold
static uint32_t s_dropMs;    // time of the open or of the last dropped repeat

static uint8_t s_scan; // SCAN_*

// Line cache: a line is drawn only when its text or look changes.
static char s_line[GFX_PAGES][VIEW_MAX + 1];
static uint8_t s_attr[GFX_PAGES]; // 0: not valid

// ------------------------------------------------------------ set point

static void range( pps_range_t *r )
{
	const pe_t *pe = ctl_pe();
	pd_pps_range( pe->pdo, pe->npdo, r );
}

// Highest current at mv; 0 if no APDO covers mv with PPS_MIN_MA.
static uint16_t max_ma( uint16_t mv )
{
	const pe_t *pe = ctl_pe();
	uint16_t ma = pd_pps_max_ma( pe->pdo, pe->npdo, mv );
	return ma >= PPS_MIN_MA ? ma : 0u;
}

// Move s_mv by dir steps of PANEL_STEP_MV inside the range. Skip voltages
// that no APDO covers. Cut the current to the limit at the new voltage
// (D3). Return true if the value changed.
static bool step_mv( int dir )
{
	pps_range_t r;
	range( &r );
	if ( !r.any )
		return false;
	int32_t mv = s_mv;
	for ( ;; )
	{
		mv += dir * (int32_t)PANEL_STEP_MV;
		if ( mv > (int32_t)r.maxMv )
			mv = r.maxMv;
		if ( mv < (int32_t)r.minMv )
			mv = r.minMv;
		if ( max_ma( (uint16_t)mv ) )
			break;
		if ( mv == (int32_t)r.maxMv || mv == (int32_t)r.minMv )
			return false; // end of the range: keep the old value
	}
	if ( mv == (int32_t)s_mv )
		return false;
	s_mv = (uint16_t)mv;
	uint16_t lim = max_ma( s_mv );
	if ( s_ma > lim )
		s_ma = lim;
	if ( s_ma < PPS_MIN_MA )
		s_ma = PPS_MIN_MA;
	return true;
}

// Move s_ma by dir steps of PANEL_STEP_MA, from PPS_MIN_MA to the limit at
// s_mv. Return true if the value changed.
static bool step_ma( int dir )
{
	uint16_t lim = max_ma( s_mv );
	if ( lim == 0 )
		return false;
	int32_t ma = (int32_t)s_ma + dir * (int32_t)PANEL_STEP_MA;
	if ( ma > (int32_t)lim )
		ma = lim;
	if ( ma < (int32_t)PPS_MIN_MA )
		ma = PPS_MIN_MA;
	if ( ma == (int32_t)s_ma )
		return false;
	s_ma = (uint16_t)ma;
	return true;
}

// With no open edit, the set point follows the policy engine target, so a
// shell "set" shows here too. No PPS target: the start value (D2) inside
// the range.
static void follow_target( void )
{
	if ( s_commitPending )
		return;
	const pe_t *pe = ctl_pe();
	if ( pe->target.kind == CT_PPS )
	{
		s_mv = pe->target.mv;
		s_ma = pe->target.ma;
		return;
	}
	s_mv = START_MV;
	s_ma = START_MA;
	pps_range_t r;
	range( &r );
	if ( !r.any )
		return;
	if ( s_mv > r.maxMv )
		s_mv = r.maxMv;
	if ( s_mv < r.minMv )
		s_mv = r.minMv;
	if ( !max_ma( s_mv ) )
	{
		// In a gap between two APDOs: the next covered voltage.
		if ( !step_mv( 1 ) )
			(void)step_mv( -1 );
	}
	uint16_t lim = max_ma( s_mv );
	if ( lim && s_ma > lim )
		s_ma = lim;
}

static void commit( uint32_t now )
{
	if ( !s_commitPending || (uint32_t)( now - s_changeMs ) < PANEL_COMMIT_MS )
		return;
	ctl_set_t r;
	int res = ctl_set_pps( s_mv, s_ma, &r );
	if ( res == PE_REQ_BUSY )
		return; // negotiation in progress: try again in the next pass
	s_commitPending = false;
	s_lastResult = res;
	s_resActive = ctl_pe()->active.rdo;
	s_resTarget = ctl_pe()->target.rdo;
	s_resCaps = ctl_pe()->c.capsRx;
}

// A refused commit shows until the contract or the target changes (a
// shell command, new capabilities, a reset) or the next commit.
static void clear_result( void )
{
	const pe_t *pe = ctl_pe();
	if ( pe->active.rdo != s_resActive || pe->target.rdo != s_resTarget || pe->c.capsRx != s_resCaps )
		s_lastResult = PE_REQ_OK;
}

// ------------------------------------------------------------ screens

static void scan_open( uint32_t now )
{
	(void)now;
	s_screen = SCR_SCAN;
	s_scan = SCAN_ASK;
}

static void setvi_open( uint32_t now )
{
	s_screen = SCR_SETVI;
	s_selI = false;
	// The long press that opens this screen goes on with repeat ticks.
	s_dropHold = true;
	s_dropMs = now;
}

static void key_menu( const key_ev_t *ev, uint32_t now )
{
	if ( ev->key == KEY_FWD && ev->kind == KEV_SHORT )
		s_cursor = (uint8_t)( ( s_cursor + 1u ) % MENU_N );
	else if ( ev->key == KEY_BACK && ev->kind == KEV_SHORT )
		s_cursor = (uint8_t)( ( s_cursor + MENU_N - 1u ) % MENU_N );
	else if ( ev->key == KEY_FWD && ev->kind == KEV_LONG )
		s_menu[s_cursor].open( now );
}

static void key_setvi( const key_ev_t *ev, uint32_t now )
{
	// Ticks of the same hold come at most KEYS_REPEAT_MS apart. The first
	// tick of a new press comes at least KEYS_REPEAT_START_MS after it.
	if ( s_dropHold )
	{
		if ( ev->kind == KEV_REPEAT && (uint32_t)( now - s_dropMs ) < KEYS_REPEAT_START_MS )
		{
			s_dropMs = now;
			return;
		}
		s_dropHold = false;
	}
	if ( ev->key == KEY_BOTH )
	{
		if ( ev->kind == KEV_SHORT )
			s_selI = !s_selI;
		else if ( ev->kind == KEV_LONG )
			s_screen = SCR_HOME;
		return;
	}
	if ( ev->kind != KEV_SHORT && ev->kind != KEV_REPEAT )
		return;
	int dir = ev->key == KEY_FWD ? 1 : -1;
	follow_target(); // start from the present set point
	if ( s_selI ? step_ma( dir ) : step_mv( dir ) )
	{
		s_commitPending = true;
		s_changeMs = now;
	}
}

void panel_key( const key_ev_t *ev, uint32_t now )
{
	switch ( s_screen )
	{
	case SCR_SETVI:
		key_setvi( ev, now );
		break;
	case SCR_SCAN:
		if ( ev->key == KEY_BACK && ev->kind == KEV_LONG )
			s_screen = SCR_HOME;
		break;
	default:
		key_menu( ev, now );
		break;
	}
}

// ------------------------------------------------------------ drawing

static void line( uint8_t page, const char *text, uint8_t scale, bool inv )
{
	uint8_t attr = (uint8_t)( 0x80u | scale | ( inv ? 0x10u : 0u ) );
	if ( s_attr[page] == attr && strcmp( s_line[page], text ) == 0 )
		return;
	s_attr[page] = attr;
	uint8_t n = 0;
	for ( ; n < VIEW_MAX && text[n]; n++ )
		s_line[page][n] = text[n];
	s_line[page][n] = 0;
	if ( scale == 2u && page + 1u < GFX_PAGES )
		s_attr[page + 1u] = 0; // the next page belongs to this line now
	uint8_t y = (uint8_t)( page * 8u );
	uint8_t h = (uint8_t)( 8u * scale );
	gfx_fill( &s_g, 0, y, GFX_W, h, false );
	gfx_text( &s_g, 0, y, text, scale );
	if ( inv )
		gfx_invert( &s_g, 0, y, GFX_W, h );
}

static void draw_values( bool invV, bool invI )
{
	char t[VIEW_MAX + 1];
	view_volts( s_mv, t );
	line( 1, t, 2, invV );
	view_amps( s_ma, t );
	line( 3, t, 2, invI );
	pps_range_t r;
	range( &r );
	view_range( &r, t );
	line( 5, t, 1, false );
}

static void draw_home( void )
{
	char t[VIEW_MAX + 1];
	view_contract( ctl_pe(), s_lastResult, t );
	line( 0, t, 1, false );
	draw_values( false, false );
	// Two menu rows; the window moves with the cursor.
	uint8_t top = s_cursor > 0u ? (uint8_t)( s_cursor - 1u ) : 0u;
	for ( uint8_t i = 0; i < 2u; i++ )
	{
		uint8_t k = (uint8_t)( top + i );
		line( (uint8_t)( 6u + i ), k < MENU_N ? s_menu[k].label : "", 1, k == s_cursor );
	}
}

static void draw_setvi( void )
{
	line( 0, "Set V/I", 1, false );
	draw_values( !s_selI, s_selI );
	line( 6, "both: V/I", 1, false );
	line( 7, "hold both: home", 1, false );
}

static void draw_scan( void )
{
	const pe_t *pe = ctl_pe();
	char t[VIEW_MAX + 1];
	line( 0, "Scan charger", 1, false );
	uint8_t page = 1;
	const char *msg = 0;
	if ( s_scan == SCAN_NO_CAPS )
		msg = "waiting";
	else if ( s_scan == SCAN_ASK || pe->srcCapResult == SCR_WAIT )
		msg = "scanning";
	else if ( pe->srcCapResult == SCR_TIMEOUT )
		msg = "no answer";
	else if ( pe->srcCapResult == SCR_NOT_SUP )
		msg = "not supported";
	else if ( pe->npdo == 0 )
		msg = "waiting";
	if ( msg )
		line( page++, msg, 1, false );
	else
		for ( uint8_t i = 0; i < pe->npdo && page < GFX_PAGES; i++ )
		{
			view_pdo( pe->pdo[i], t );
			line( page++, t, 1, false );
		}
	while ( page < GFX_PAGES )
		line( page++, "", 1, false );
}

// ------------------------------------------------------------ API

void panel_init( uint32_t now )
{
	(void)now;
	gfx_init( &s_g );
	memset( s_attr, 0, sizeof( s_attr ) );
	s_screen = SCR_HOME;
	s_cursor = 0;
	s_selI = false;
	s_commitPending = false;
	s_lastResult = PE_REQ_OK;
	s_dropHold = false;
	s_scan = SCAN_ASK;
	follow_target();
}

void panel_step( uint32_t now )
{
	clear_result();
	commit( now );
	if ( s_screen == SCR_SCAN && s_scan != SCAN_WAIT )
	{
		int r = ctl_scan();
		if ( r == PE_REQ_OK )
			s_scan = SCAN_WAIT;
		else if ( r == PE_REQ_NO_CAPS )
			s_scan = SCAN_NO_CAPS;
		// PE_REQ_BUSY: try again in the next pass.
	}
	follow_target();

	if ( s_screen == SCR_SETVI )
		draw_setvi();
	else if ( s_screen == SCR_SCAN )
		draw_scan();
	else
		draw_home();
}

gfx_t *panel_gfx( void )
{
	return &s_g;
}
