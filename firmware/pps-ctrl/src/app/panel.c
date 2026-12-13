// Control panel. See panel.h.
//
// Screens as the approved canvas (version 1797171992-fb32 for Set V/I,
// Limits and the scan list; the home screen of version 1797168076-4d12
// with the Limits item and the L tag; control panel D25, D32-D47). The
// pixel reference is the golden frames in test/golden/ (D29, D46):
// - Home (layout H4): V and I in 7-seg digits on the left; in the right
//   column the state (status word, contract voltage, contract current),
//   a 1 px rule and the effective range (2 lines); the L tag when the
//   user limits cut the range; one menu row "< item >" at the bottom.
// - Set V/I and Limits (navigation model A, D32): a list with a pointer.
//   Hold fwd edits the focused value in a rounded white box; the value
//   is saved 2 s after the last key event (D33). Hold back goes home.
// - Scan charger: rounded inverted heading, then one row per PDO with a
//   pointer on the focused row, 5 rows, a scroll bar for more (D45); or a
//   centred status text. While the screen is open it scans again 3 s
//   after each answer or time-out (owner); a later scan updates the list
//   in place and a failed later scan keeps the last list.
// Keys: home: short fwd/back = next/previous item (wrap), long fwd =
// open. Lists: short fwd/back = next/previous row (wrap). KEY_BOTH does
// nothing.
//
// Redraw (D28): the panel builds a screen model on each pass. Only when
// the model changes, it draws the full screen into a back buffer, then
// gfx_sync() copies the changed bytes into the front buffer.

#include <stdbool.h>
#include <string.h>

#include "app/ctl.h"
#include "app/keys.h"
#include "app/panel.h"
#include "app/settings.h"
#include "app/view.h"
#include "pd/pps_limits.h"

#define SCR_HOME   0
#define SCR_SETVI  1
#define SCR_SCAN   2
#define SCR_LIMITS 3

#define SCAN_ASK     0 // ctl_scan() not accepted yet (BUSY: try again)
#define SCAN_WAIT    1 // accepted: show srcCapResult
#define SCAN_NO_CAPS 2 // ctl_scan() gave PE_REQ_NO_CAPS (try again)

// Set V/I start value with no PPS set point (D2).
#define START_MV 5000u
#define START_MA PPS_MIN_MA

// Layout (render.c of the canvas; plan.md section 2, step 4c).
#define DX        2  // home: x of the 7-seg digits
#define AX        6  // Set V/I: x of the 7-seg digits (pointer column 0-3)
#define RX        74 // x of the right column
#define H_YV      0  // home: V row
#define H_YI      27 // home: I row
#define H_YST     0  // home: status word; contract V and I 9 and 18 px lower
#define H_RULE    27 // home: rule between state and range
#define H_YR      30 // home: range lines (y, y + 9)
#define S_YV      1  // Set V/I: V row
#define S_YI      24 // Set V/I: I row
#define MENU_Y    56 // home menu row, hints
#define SCAN_Y0   18 // first list row
#define SCAN_ROWS 5  // list rows that show
#define SCAN_TX   6  // x of the list text
#define THUMB_MIN 6  // scroll bar thumb, lowest height
#define LIM_ROWS  4  // Limits: switch, min V, max V, max I

// A PDO row never wraps: a list row holds 19 characters, (124 - 6) / 6
// (D30).
_Static_assert( VIEW_MAX <= 19, "a scan row must fit in one list line" );

// Scan status texts (model msg 1-4).
static const char *const s_msgText[] = { "", "scanning", "no answer", "not supported", "waiting" };
#define MSG_SCANNING 1
#define MSG_NO_ANSWER 2
#define MSG_NOT_SUP 3
#define MSG_WAITING 4

static void scan_open( uint32_t now );
static void setvi_open( uint32_t now );
static void limits_open( uint32_t now );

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
	{ "Limits", limits_open },
#ifdef PANEL_TEST_ITEM
	{ "Test item", panel_test_open },
#endif
};
#define MENU_N ( sizeof( s_menu ) / sizeof( s_menu[0] ) )

// All inputs of a frame. Fields that a screen does not show stay 0.
typedef struct
{
	uint8_t screen;
	uint8_t cursor; // home: menu item
	uint8_t focus;  // Set V/I, Limits, scan list: focused row
	uint8_t edit;   // Set V/I, Limits: edit mode
	uint8_t tag;    // home: L tag
	uint8_t msg;    // scan: status text (0: the list shows)
	uint8_t nrow;   // scan: list rows
	uint8_t first;  // scan: first row that shows
	uint16_t mv;    // home, Set V/I: set point
	uint16_t ma;
	pps_user_t lim; // Limits: values that show
	char st[VIEW_MAX + 1]; // home: status word, contract V and I
	char cv[VIEW_MAX + 1];
	char ci[VIEW_MAX + 1];
	char r1[VIEW_MAX + 1]; // home: range lines
	char r2[VIEW_MAX + 1];
	char line[VIEW_MAX + 1]; // Set V/I range line, Limits reference line
	uint32_t pdo[PD_MAX_OBJ]; // scan: the rows
} model_t;

static gfx_t s_front; // what the display shows
static gfx_t s_back;  // the panel draws here
static model_t s_drawn; // model of the front buffer
static bool s_drawnValid;

static uint8_t s_screen;
static uint8_t s_cursor;

static uint16_t s_mv;        // set point shown and edited
static uint16_t s_ma;
static bool s_commitPending; // a saved set point is not accepted yet (BUSY)
static int s_lastResult;     // result of the last commit (PE_REQ_*)
static uint32_t s_resActive; // contract RDO at that commit
static uint32_t s_resTarget; // target RDO at that commit
static uint32_t s_resCaps;   // Source_Capabilities count at that commit

// Navigation model A (D32, D33).
static uint8_t s_focus;      // focused row
static bool s_edit;          // edit mode
static bool s_drop;          // drop key events until all keys are up
static bool s_wasDown;       // keys_any_down() in the last pass
static uint32_t s_saveMs;    // the save timer starts here
static uint16_t s_startMv;   // Set V/I: set point at the edit entry
static uint16_t s_startMa;
static pps_user_t s_lim;     // Limits: values in edit

static uint8_t s_scan;  // SCAN_*
static uint8_t s_first; // scan: first row that shows
static bool s_scanWait;    // our Get_Source_Cap is open (SCR_WAIT)
static uint8_t s_scanLast; // SCR_* of the last scan of this open that ended
static bool s_haveList;    // a scan of this open gave capabilities
static uint32_t s_scanEndMs; // time when the last scan ended

// ------------------------------------------------------------ set point

// Effective range: the charger range cut by the floor and the user
// limits (D36, D39).
static void range( pps_range_t *r )
{
	const pe_t *pe = ctl_pe();
	pd_pps_eff_range( pe->pdo, pe->npdo, ctl_user_limits(), r );
}

// Highest current at mv in the effective range; 0 if mv is outside it or
// the current there is below PPS_MIN_MA.
static uint16_t max_ma( uint16_t mv )
{
	const pe_t *pe = ctl_pe();
	uint16_t ma = pd_pps_eff_max_ma( pe->pdo, pe->npdo, ctl_user_limits(), mv );
	ma = (uint16_t)( ma / PANEL_STEP_MA * PANEL_STEP_MA );
	return ma >= PPS_MIN_MA ? ma : 0u;
}

// Move s_mv by dir steps of PANEL_STEP_MV inside the effective range. Skip
// voltages that no APDO covers. Cut the current to the limit at the new
// voltage (D3). Return true if the value changed.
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
// the effective range.
static void follow_target( void )
{
	if ( s_commitPending || ( s_screen == SCR_SETVI && s_edit ) )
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

// The saved set point goes to the policy; BUSY: try again in the next
// pass, also on other screens (D18, D33).
static void commit( void )
{
	if ( !s_commitPending )
		return;
	ctl_set_t r;
	int res = ctl_set_pps( s_mv, s_ma, &r );
	if ( res == PE_REQ_BUSY )
		return; // negotiation in progress: try again in the next pass
	s_commitPending = false;
	s_lastResult = res == PE_REQ_SAME ? PE_REQ_OK : res;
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

// ------------------------------------------------------------ limits

static bool same_limits( const pps_user_t *a, const pps_user_t *b )
{
	return a->on == b->on && a->minMv == b->minMv && a->maxMv == b->maxMv && a->maxMa == b->maxMa;
}

// One step of a Limits value (row 1-3) inside its bounds (D35). Return
// true if the value changed.
static bool step_limit( uint8_t row, int dir )
{
	uint16_t *v;
	int32_t lo, hi, st;
	if ( row == 1 )
	{
		v = &s_lim.minMv;
		lo = LIM_V_LO;
		hi = s_lim.maxMv;
		st = PANEL_STEP_MV;
	}
	else if ( row == 2 )
	{
		v = &s_lim.maxMv;
		lo = s_lim.minMv;
		hi = LIM_V_HI;
		st = PANEL_STEP_MV;
	}
	else
	{
		v = &s_lim.maxMa;
		lo = LIM_I_LO;
		hi = LIM_I_HI;
		st = PANEL_STEP_MA;
	}
	int32_t n = (int32_t)*v + dir * st;
	if ( n > hi )
		n = hi;
	if ( n < lo )
		n = lo;
	if ( n == (int32_t)*v )
		return false;
	*v = (uint16_t)n;
	return true;
}

// ------------------------------------------------------------ screens

static void scan_open( uint32_t now )
{
	(void)now;
	s_screen = SCR_SCAN;
	s_scan = SCAN_ASK;
	s_first = 0;
	s_focus = 0;
	s_scanWait = false;
	s_scanLast = SCR_NONE;
	s_haveList = false;
}

// Scan charger: ask, wait for the end, ask again PANEL_RESCAN_MS later.
// BUSY: try again in the next pass. Only while the screen is open.
static void scan_step( uint32_t now )
{
	const pe_t *pe = ctl_pe();
	if ( s_scanWait )
	{
		if ( pe->srcCapResult == SCR_WAIT )
			return;
		s_scanWait = false;
		s_scanLast = pe->srcCapResult;
		if ( s_scanLast == SCR_CAPS )
			s_haveList = true;
		s_scanEndMs = now;
		s_scan = SCAN_WAIT;
		return;
	}
	if ( s_scan == SCAN_WAIT && (uint32_t)( now - s_scanEndMs ) >= PANEL_RESCAN_MS )
		s_scan = SCAN_ASK;
	if ( s_scan == SCAN_WAIT )
		return;
	int r = ctl_scan();
	if ( r == PE_REQ_OK )
	{
		s_scan = SCAN_WAIT;
		s_scanWait = true;
	}
	else if ( r == PE_REQ_NO_CAPS )
		s_scan = SCAN_NO_CAPS;
	// PE_REQ_BUSY: try again in the next pass.
}

static void list_open( uint8_t screen )
{
	s_screen = screen;
	s_focus = 0;
	s_edit = false;
}

static void setvi_open( uint32_t now )
{
	(void)now;
	list_open( SCR_SETVI );
}

static void limits_open( uint32_t now )
{
	(void)now;
	list_open( SCR_LIMITS );
}

// Scan status: 0 when the list shows, else MSG_*. After the first list
// the list stays during later scans and after a failed later scan.
static uint8_t scan_msg( void )
{
	const pe_t *pe = ctl_pe();
	if ( s_haveList && pe->npdo )
		return 0;
	if ( s_scan == SCAN_NO_CAPS )
		return MSG_WAITING;
	if ( s_scanLast == SCR_NONE )
		return MSG_SCANNING; // the first scan of this open
	if ( s_scanLast == SCR_TIMEOUT )
		return MSG_NO_ANSWER;
	if ( s_scanLast == SCR_NOT_SUP )
		return MSG_NOT_SUP;
	return MSG_WAITING; // capabilities, but none now (a reset)
}

// Rows of the scan list (0 when a status text shows).
static uint8_t scan_rows( void )
{
	if ( scan_msg() )
		return 0;
	uint8_t n = ctl_pe()->npdo;
	return n < PD_MAX_OBJ ? n : PD_MAX_OBJ;
}

// Keep the focus on a row and the first row so that the focus shows
// (D45); new capabilities can have fewer rows.
static void scan_clamp( uint8_t n )
{
	if ( n == 0 )
	{
		s_focus = 0;
		s_first = 0;
		return;
	}
	if ( s_focus > n - 1u )
		s_focus = (uint8_t)( n - 1u );
	if ( s_focus > s_first + SCAN_ROWS - 1u )
		s_first = (uint8_t)( s_focus - ( SCAN_ROWS - 1u ) );
	if ( s_focus < s_first )
		s_first = s_focus;
	uint8_t top = n > SCAN_ROWS ? (uint8_t)( n - SCAN_ROWS ) : 0u;
	if ( s_first > top )
		s_first = top;
}

// Next or previous row of n, with wrap (D32, D45).
static uint8_t wrap_step( uint8_t row, uint8_t n, int dir )
{
	return (uint8_t)( dir > 0 ? ( row + 1u ) % n : ( row + n - 1u ) % n );
}

static void key_menu( const key_ev_t *ev, uint32_t now )
{
	if ( ev->key == KEY_FWD && ev->kind == KEV_SHORT )
		s_cursor = wrap_step( s_cursor, (uint8_t)MENU_N, 1 );
	else if ( ev->key == KEY_BACK && ev->kind == KEV_SHORT )
		s_cursor = wrap_step( s_cursor, (uint8_t)MENU_N, -1 );
	else if ( ev->key == KEY_FWD && ev->kind == KEV_LONG )
		s_menu[s_cursor].open( now );
}

// Edit entry on the focused value row (D32, D33).
static void edit_start( uint32_t now )
{
	s_edit = true;
	s_drop = true; // the rest of the hold that opened the edit
	s_saveMs = now;
	if ( s_screen == SCR_SETVI )
	{
		follow_target();
		s_startMv = s_mv;
		s_startMa = s_ma;
	}
	else
		s_lim = *ctl_user_limits();
}

// Edit end, 2 s after the last key event: save, back to list mode.
static void edit_save( void )
{
	s_edit = false;
	if ( s_screen == SCR_SETVI )
	{
		// An end value equal to the start value commits nothing (D34).
		if ( s_mv != s_startMv || s_ma != s_startMa )
		{
			s_commitPending = true;
			commit();
		}
	}
	else
	{
		// Only the edited value goes onto the limits now in force: a shell
		// "limit" during the edit stays. Keep min V <= max V.
		pps_user_t u = *ctl_user_limits();
		if ( s_focus == 1 )
			u.minMv = s_lim.minMv < u.maxMv ? s_lim.minMv : u.maxMv;
		else if ( s_focus == 2 )
			u.maxMv = s_lim.maxMv > u.minMv ? s_lim.maxMv : u.minMv;
		else
			u.maxMa = s_lim.maxMa;
		// A failed flash write goes again, also with the same values.
		if ( !same_limits( &u, ctl_user_limits() ) || settings_state() == SET_FAILED )
			ctl_set_limits( &u );
	}
}

// Set V/I (2 rows) and Limits (4 rows), navigation model A (D32).
static void key_list( const key_ev_t *ev, uint32_t now )
{
	if ( ev->key == KEY_BOTH || s_drop )
		return;
	uint8_t rows = s_screen == SCR_SETVI ? 2u : LIM_ROWS;
	int dir = ev->key == KEY_FWD ? 1 : -1;
	if ( s_edit )
	{
		if ( ev->kind != KEV_SHORT && ev->kind != KEV_REPEAT )
			return; // a long press does nothing in edit mode
		s_saveMs = now;
		if ( s_screen == SCR_SETVI )
			(void)( s_focus ? step_ma( dir ) : step_mv( dir ) );
		else
			(void)step_limit( s_focus, dir );
		return;
	}
	if ( ev->kind == KEV_SHORT )
		s_focus = wrap_step( s_focus, rows, dir );
	else if ( ev->kind == KEV_LONG && ev->key == KEY_BACK )
	{
		// Leaving Limits after a failed flash write: try the save again.
		if ( s_screen == SCR_LIMITS && settings_state() == SET_FAILED )
			ctl_set_limits( ctl_user_limits() );
		s_screen = SCR_HOME;
	}
	else if ( ev->kind == KEV_LONG )
	{
		if ( s_screen == SCR_LIMITS && s_focus == 0 )
		{
			// The switch changes at once (no edit mode).
			pps_user_t u = *ctl_user_limits();
			u.on = !u.on;
			ctl_set_limits( &u );
		}
		else
			edit_start( now );
	}
}

static void key_scan( const key_ev_t *ev )
{
	if ( ev->key == KEY_BACK && ev->kind == KEV_LONG )
	{
		s_screen = SCR_HOME;
		return;
	}
	if ( ev->kind != KEV_SHORT || ev->key == KEY_BOTH )
		return; // a repeat or a long fwd does nothing here
	uint8_t n = scan_rows();
	if ( n == 0 )
		return;
	s_focus = wrap_step( s_focus, n, ev->key == KEY_FWD ? 1 : -1 );
	scan_clamp( n );
}

void panel_key( const key_ev_t *ev, uint32_t now )
{
	switch ( s_screen )
	{
	case SCR_SETVI:
	case SCR_LIMITS:
		key_list( ev, now );
		break;
	case SCR_SCAN:
		key_scan( ev );
		break;
	default:
		key_menu( ev, now );
		break;
	}
}

// ------------------------------------------------------------ drawing

// x that centres a text on its advance width (home menu row).
static uint8_t centre_adv( const char *s )
{
	return (uint8_t)( ( GFX_W - gfx_text_w( s ) ) / 2 );
}

// x that centres a text on its ink width (heading, hints, status texts):
// the last character cell has 1 blank column.
static uint8_t centre_ink( const char *s )
{
	return (uint8_t)( ( GFX_W - ( gfx_text_w( s ) - 1 ) ) / 2 );
}

// Rounded inverted heading with dark centred text (scan, Limits).
static void heading( gfx_t *g, const char *t )
{
	gfx_fill_round( g, 0, 0, GFX_W, 10 );
	gfx_text( g, centre_ink( t ), 1, t, false );
}

static void draw_home( gfx_t *g, const model_t *m )
{
	char v[VIEW_MAX + 1], i[VIEW_MAX + 1];
	view_volts( m->mv, v );
	view_amps( m->ma, i );
	gfx_seg7( g, DX, H_YV, v, true );
	gfx_seg7( g, DX, H_YI, i, true );
	gfx_text( g, RX, H_YST, m->st, true );
	gfx_text( g, RX, H_YST + 9, m->cv, true );
	gfx_text( g, RX, H_YST + 18, m->ci, true );
	gfx_fill( g, RX, H_RULE, GFX_W - RX, 1, true );
	gfx_text( g, RX, H_YR, m->r1, true );
	gfx_text( g, RX, H_YR + 9, m->r2, true );
	// "< label >" (no strcat in the firmware C library).
	char row[24];
	const char *l = s_menu[m->cursor].label;
	uint8_t n = 0;
	row[n++] = '<';
	row[n++] = ' ';
	while ( *l && n < sizeof( row ) - 3u )
		row[n++] = *l++;
	row[n++] = ' ';
	row[n++] = '>';
	row[n] = 0;
	gfx_text( g, centre_adv( row ), MENU_Y, row, true );
	if ( m->tag )
	{
		// L tag (D39): 9 x 11 at x 61-69, y 32-42.
		gfx_fill_round( g, 61, 32, 9, 11 );
		gfx_text( g, 63, 34, "L", false );
	}
}

static void draw_setvi( gfx_t *g, const model_t *m )
{
	char val[2][VIEW_MAX + 1];
	view_volts( m->mv, val[0] );
	view_amps( m->ma, val[1] );
	static const uint8_t yy[2] = { S_YV, S_YI };
	for ( uint8_t k = 0; k < 2u; k++ )
	{
		bool boxed = m->edit && k == m->focus;
		if ( boxed )
		{
			// Ink width = advance - 2; 2 px margin left and right, 1 px
			// above and below.
			uint8_t iw = (uint8_t)( gfx_seg7_w( val[k] ) - 2u );
			gfx_fill_round( g, AX - 2, (uint8_t)( yy[k] - 1u ), (uint8_t)( iw + 4u ), GFX_SEG7_H + 2 );
		}
		else if ( !m->edit && k == m->focus )
			gfx_pointer( g, 0, (uint8_t)( yy[k] + 10u ) );
		gfx_seg7( g, AX, yy[k], val[k], !boxed );
	}
	gfx_text( g, 80, 8, "Set V/I", true );
	gfx_text( g, centre_ink( m->line ), 48, m->line, true );
	const char *hint = m->edit ? "saves after 2 s" : "hold fwd: edit";
	gfx_text( g, centre_ink( hint ), MENU_Y, hint, true );
}

static void draw_limits( gfx_t *g, const model_t *m )
{
	heading( g, "Limits" );
	static const char *const lab[LIM_ROWS] = { "Limits", "min V", "max V", "max I" };
	char val[LIM_ROWS][VIEW_MAX + 1];
	strcpy( val[0], m->lim.on ? "on" : "off" );
	view_volts( m->lim.minMv, val[1] );
	view_volts( m->lim.maxMv, val[2] );
	view_amps( m->lim.maxMa, val[3] );
	uint8_t y = 11;
	for ( uint8_t k = 0; k < LIM_ROWS; k++ )
	{
		if ( k == m->focus )
		{
			// Focused row: 18 px, value at 2x right-aligned (ink ends at
			// x 124), then 1 px gap.
			uint8_t iw = (uint8_t)( gfx_text2_w( val[k] ) - 2u );
			uint8_t vx = (uint8_t)( 124u - iw + 1u );
			if ( m->edit )
				gfx_fill_round( g, (uint8_t)( vx - 2u ), (uint8_t)( y + 1u ), (uint8_t)( iw + 4u ), 16 );
			else
				gfx_pointer( g, 0, (uint8_t)( y + 8u ) );
			gfx_text( g, 6, (uint8_t)( y + 5u ), lab[k], true );
			gfx_text2( g, vx, (uint8_t)( y + 2u ), val[k], !m->edit );
			y = (uint8_t)( y + 19u );
		}
		else
		{
			gfx_text( g, 6, y, lab[k], true );
			uint8_t iw = (uint8_t)( gfx_text_w( val[k] ) - 1u );
			gfx_text( g, (uint8_t)( 124u - iw + 1u ), y, val[k], true );
			y = (uint8_t)( y + 8u );
		}
	}
	gfx_text( g, centre_ink( m->line ), 55, m->line, true );
}

static void draw_scan( gfx_t *g, const model_t *m )
{
	heading( g, "Scan charger" );
	if ( m->msg )
	{
		// One status line, centred below the heading (y 10-63).
		const char *t = s_msgText[m->msg];
		gfx_text( g, centre_ink( t ), 10 + ( GFX_H - 10 - 8 ) / 2, t, true );
		return;
	}
	char t[VIEW_MAX + 1];
	uint8_t vis = 0;
	for ( uint8_t k = 0; k < SCAN_ROWS && m->first + k < m->nrow; k++ )
	{
		uint8_t y = (uint8_t)( SCAN_Y0 + 8u * k );
		if ( m->first + k == m->focus )
			gfx_pointer( g, 0, (uint8_t)( y + 3u ) );
		view_pdo( m->pdo[m->first + k], t );
		gfx_text( g, SCAN_TX, y, t, true );
		vis++;
	}
	if ( vis < m->nrow )
	{
		// Dashed track (1 px on, 1 px off), then the solid thumb.
		const uint8_t track = 8u * SCAN_ROWS;
		for ( uint8_t y = 0; y < track; y += 2u )
			gfx_fill( g, 126, (uint8_t)( SCAN_Y0 + y ), 1, 1, true );
		uint8_t th = (uint8_t)( track * vis / m->nrow );
		if ( th < THUMB_MIN )
			th = THUMB_MIN;
		uint8_t ty = (uint8_t)( SCAN_Y0 + ( track - th ) * m->first / ( m->nrow - vis ) );
		gfx_fill( g, 125, ty, 3, th, true );
	}
}

// L tag rule (D39): limits on and the effective range differs from the
// charger range, or nothing is left.
static bool limit_tag( void )
{
	const pe_t *pe = ctl_pe();
	const pps_user_t *u = ctl_user_limits();
	if ( !u->on )
		return false;
	pps_range_t c, e;
	pd_pps_range( pe->pdo, pe->npdo, &c );
	pd_pps_eff_range( pe->pdo, pe->npdo, u, &e );
	if ( !c.any )
		return false;
	return !e.any || e.minMv != c.minMv || e.maxMv != c.maxMv || e.maxMa != c.maxMa;
}

// The model of the screen now.
static void build( model_t *m )
{
	memset( m, 0, sizeof( *m ) ); // padding too: models compare with memcmp()
	m->screen = s_screen;
	const pe_t *pe = ctl_pe();
	if ( s_screen == SCR_SCAN )
	{
		m->msg = scan_msg();
		m->nrow = scan_rows();
		scan_clamp( m->nrow );
		m->focus = s_focus;
		m->first = s_first;
		for ( uint8_t k = 0; k < m->nrow; k++ )
			m->pdo[k] = pe->pdo[k];
		return;
	}
	if ( s_screen == SCR_LIMITS )
	{
		m->focus = s_focus;
		m->edit = s_edit;
		m->lim = s_edit ? s_lim : *ctl_user_limits();
		view_charger_line( pe->pdo, pe->npdo, m->line );
		return;
	}
	m->mv = s_mv;
	m->ma = s_ma;
	pps_range_t r;
	range( &r );
	if ( s_screen == SCR_SETVI )
	{
		m->focus = s_focus;
		m->edit = s_edit;
		view_range_line( &r, m->line );
		return;
	}
	m->cursor = s_cursor;
	m->tag = limit_tag();
	view_range( &r, m->r1, m->r2 );
	view_contract( pe, s_lastResult, m->st, m->cv, m->ci );
}

// ------------------------------------------------------------ API

void panel_init( uint32_t now )
{
	(void)now;
	gfx_init( &s_front );
	s_drawnValid = false;
	s_screen = SCR_HOME;
	s_cursor = 0;
	s_focus = 0;
	s_edit = false;
	s_drop = false;
	s_wasDown = false;
	s_commitPending = false;
	s_lastResult = PE_REQ_OK;
	s_scan = SCAN_ASK;
	s_first = 0;
	follow_target();
}

void panel_step( uint32_t now )
{
	// Save timer (D33): it restarts when all keys go up and never ends
	// while a key is down.
	bool down = keys_any_down();
	if ( s_drop && !down )
		s_drop = false;
	if ( s_edit )
	{
		if ( s_wasDown && !down )
			s_saveMs = now;
		if ( !down && (uint32_t)( now - s_saveMs ) >= PANEL_SAVE_MS )
			edit_save();
	}
	s_wasDown = down;

	clear_result();
	commit();
	if ( s_screen == SCR_SCAN )
		scan_step( now );
	follow_target();

	model_t m;
	build( &m );
	if ( s_drawnValid && memcmp( &m, &s_drawn, sizeof( m ) ) == 0 )
		return; // no change: no drawing
	gfx_clear( &s_back ); // 4 bytes at a time
	if ( m.screen == SCR_SETVI )
		draw_setvi( &s_back, &m );
	else if ( m.screen == SCR_LIMITS )
		draw_limits( &s_back, &m );
	else if ( m.screen == SCR_SCAN )
		draw_scan( &s_back, &m );
	else
		draw_home( &s_back, &m );
	gfx_sync( &s_front, &s_back );
	s_drawn = m;
	s_drawnValid = true;
}

gfx_t *panel_gfx( void )
{
	return &s_front;
}
