// Control panel. See panel.h.
//
// Screens as the approved canvas (home: version 1797168076-4d12, other
// screens: version 1797166530-2703; control panel D25); the pixel
// reference is the golden frames in test/golden/ (D29):
// - Home (layout H4): V and I in 7-seg digits on the left; in the right
//   column the state (status word, contract voltage, contract current),
//   a 1 px rule and the range (2 lines); one menu row "< item >" at the
//   bottom.
// - Set V/I: V and I, the selected value in a rounded inverted box; title
//   and range in the right column; hint "both: V/I".
// - Scan charger: rounded inverted heading, then one row per PDO with a
//   bullet, 5 rows, a scroll bar for more (D30); or a centred status text.
// Keys (D1, D25): home: short fwd/back = next/previous item (wrap), long
// fwd = open. Set V/I: one key steps the value (short press or hold), both
// keys switch V and I, both keys held go home. Scan: short fwd/back = next
// or previous row (stop at the ends), long back = home.
//
// Redraw (D28): the panel builds a screen model on each pass. Only when
// the model changes, it draws the full screen into a back buffer, then
// gfx_sync() copies the changed bytes into the front buffer.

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

// Layout (render.c of the canvas; plan.md section 2).
#define DX        2  // x of the 7-seg digits
#define RX        74 // x of the right column
#define H_YV      0  // home: V row
#define H_YI      27 // home: I row
#define H_YST     0  // home: status word; contract V and I 9 and 18 px lower
#define H_RULE    27 // home: rule between state and range
#define H_YR      30 // home: range lines (y, y + 9)
#define S_YV      1  // Set V/I: V row
#define S_YI      24 // Set V/I: I row
#define MENU_Y    56 // home menu row, Set V/I hint
#define SCAN_Y0   18 // first list row
#define SCAN_ROWS 5  // list rows that show
#define SCAN_TX   6  // x of the list text
#define THUMB_MIN 6  // scroll bar thumb, lowest height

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

// All inputs of a frame. Fields that a screen does not show stay 0.
typedef struct
{
	uint8_t screen;
	uint8_t cursor; // home: menu item
	uint8_t selI;   // Set V/I: current selected
	uint8_t msg;    // scan: status text (0: the list shows)
	uint8_t nrow;   // scan: list rows
	uint8_t first;  // scan: first row that shows
	uint16_t mv;    // home, Set V/I: set point
	uint16_t ma;
	char st[VIEW_MAX + 1]; // home: status word, contract V and I
	char cv[VIEW_MAX + 1];
	char ci[VIEW_MAX + 1];
	char r1[VIEW_MAX + 1]; // home, Set V/I: range lines
	char r2[VIEW_MAX + 1];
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
static bool s_selI;          // Set V/I: current selected
static bool s_commitPending; // a change is not sent yet (open edit)
static uint32_t s_changeMs;  // time of the last change
static int s_lastResult;     // result of the last commit (PE_REQ_*)
static uint32_t s_resActive; // contract RDO at that commit
static uint32_t s_resTarget; // target RDO at that commit
static uint32_t s_resCaps;   // Source_Capabilities count at that commit
static bool s_dropHold;      // Set V/I: drop the repeats of the opening hold
static uint32_t s_dropMs;    // time of the open or of the last dropped repeat

static uint8_t s_scan;  // SCAN_*
static uint8_t s_first; // scan: first row that shows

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
	s_first = 0;
}

static void setvi_open( uint32_t now )
{
	s_screen = SCR_SETVI;
	s_selI = false;
	// The long press that opens this screen goes on with repeat ticks.
	s_dropHold = true;
	s_dropMs = now;
}

// Scan status: 0 when the list shows, else MSG_*.
static uint8_t scan_msg( void )
{
	const pe_t *pe = ctl_pe();
	if ( s_scan == SCAN_NO_CAPS )
		return MSG_WAITING;
	if ( s_scan == SCAN_ASK || pe->srcCapResult == SCR_WAIT )
		return MSG_SCANNING;
	if ( pe->srcCapResult == SCR_TIMEOUT )
		return MSG_NO_ANSWER;
	if ( pe->srcCapResult == SCR_NOT_SUP )
		return MSG_NOT_SUP;
	if ( pe->npdo == 0 )
		return MSG_WAITING;
	return 0;
}

// Rows of the scan list (0 when a status text shows).
static uint8_t scan_rows( void )
{
	if ( scan_msg() )
		return 0;
	uint8_t n = ctl_pe()->npdo;
	return n < PD_MAX_OBJ ? n : PD_MAX_OBJ;
}

// Keep the first row in 0 .. n - SCAN_ROWS (new capabilities can have
// fewer rows).
static void scan_clamp( uint8_t n )
{
	uint8_t top = n > SCAN_ROWS ? (uint8_t)( n - SCAN_ROWS ) : 0u;
	if ( s_first > top )
		s_first = top;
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

static void key_scan( const key_ev_t *ev )
{
	if ( ev->key == KEY_BACK && ev->kind == KEV_LONG )
	{
		s_screen = SCR_HOME;
		return;
	}
	if ( ev->kind != KEV_SHORT )
		return; // a repeat or a long fwd does nothing here
	uint8_t n = scan_rows();
	scan_clamp( n );
	if ( ev->key == KEY_FWD && n > SCAN_ROWS && s_first < n - SCAN_ROWS )
		s_first++;
	else if ( ev->key == KEY_BACK && s_first > 0 )
		s_first--;
}

void panel_key( const key_ev_t *ev, uint32_t now )
{
	switch ( s_screen )
	{
	case SCR_SETVI:
		key_setvi( ev, now );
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

// x that centres a text on its ink width (heading, hint, status texts):
// the last character cell has 1 blank column.
static uint8_t centre_ink( const char *s )
{
	return (uint8_t)( ( GFX_W - ( gfx_text_w( s ) - 1 ) ) / 2 );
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
}

static void draw_setvi( gfx_t *g, const model_t *m )
{
	char val[2][VIEW_MAX + 1];
	view_volts( m->mv, val[0] );
	view_amps( m->ma, val[1] );
	static const uint8_t yy[2] = { S_YV, S_YI };
	for ( uint8_t k = 0; k < 2u; k++ )
	{
		bool sel = k == m->selI;
		if ( sel )
		{
			// Ink width = advance - 2; 2 px margin left and right, 1 px
			// above and below.
			uint8_t iw = (uint8_t)( gfx_seg7_w( val[k] ) - 2u );
			gfx_fill_round( g, DX - 2, (uint8_t)( yy[k] - 1u ), (uint8_t)( iw + 4u ), GFX_SEG7_H + 2 );
		}
		gfx_seg7( g, DX, yy[k], val[k], !sel );
	}
	gfx_text( g, RX, S_YV + ( GFX_SEG7_H - 8 ) / 2 + 1, "Set V/I", true );
	gfx_text( g, RX, S_YI, m->r1, true );
	gfx_text( g, RX, S_YI + 10, m->r2, true );
	gfx_text( g, centre_ink( "both: V/I" ), MENU_Y, "both: V/I", true );
}

static void draw_scan( gfx_t *g, const model_t *m )
{
	gfx_fill_round( g, 0, 0, GFX_W, 10 );
	gfx_text( g, centre_ink( "Scan charger" ), 1, "Scan charger", false );
	if ( m->msg )
	{
		// One status line, centred below the heading (y 10-63).
		const char *t = s_msgText[m->msg];
		gfx_text( g, centre_ink( t ), 10 + ( GFX_H - 10 - 8 ) / 2, t, true );
		return;
	}
	char t[VIEW_MAX + 1];
	for ( uint8_t k = 0; k < SCAN_ROWS && m->first + k < m->nrow; k++ )
	{
		uint8_t y = (uint8_t)( SCAN_Y0 + 8u * k );
		gfx_fill( g, 0, (uint8_t)( y + 2u ), 3, 3, true );
		view_pdo( m->pdo[m->first + k], t );
		gfx_text( g, SCAN_TX, y, t, true );
	}
	if ( m->nrow > SCAN_ROWS )
	{
		// Dashed track (1 px on, 1 px off), then the solid thumb.
		const uint8_t track = 8u * SCAN_ROWS;
		for ( uint8_t y = 0; y < track; y += 2u )
			gfx_fill( g, 126, (uint8_t)( SCAN_Y0 + y ), 1, 1, true );
		uint8_t th = (uint8_t)( track * SCAN_ROWS / m->nrow );
		if ( th < THUMB_MIN )
			th = THUMB_MIN;
		uint8_t ty = (uint8_t)( SCAN_Y0 + ( track - th ) * m->first / ( m->nrow - SCAN_ROWS ) );
		gfx_fill( g, 125, ty, 3, th, true );
	}
}

// The model of the screen now.
static void build( model_t *m )
{
	memset( m, 0, sizeof( *m ) ); // padding too: models compare with memcmp()
	m->screen = s_screen;
	if ( s_screen == SCR_SCAN )
	{
		m->msg = scan_msg();
		m->nrow = scan_rows();
		scan_clamp( m->nrow );
		m->first = s_first;
		for ( uint8_t k = 0; k < m->nrow; k++ )
			m->pdo[k] = ctl_pe()->pdo[k];
		return;
	}
	m->mv = s_mv;
	m->ma = s_ma;
	pps_range_t r;
	range( &r );
	view_range( &r, m->r1, m->r2 );
	if ( s_screen == SCR_SETVI )
		m->selI = s_selI;
	else
	{
		m->cursor = s_cursor;
		view_contract( ctl_pe(), s_lastResult, m->st, m->cv, m->ci );
	}
}

// ------------------------------------------------------------ API

void panel_init( uint32_t now )
{
	(void)now;
	gfx_init( &s_front );
	s_drawnValid = false;
	s_screen = SCR_HOME;
	s_cursor = 0;
	s_selI = false;
	s_commitPending = false;
	s_lastResult = PE_REQ_OK;
	s_dropHold = false;
	s_scan = SCAN_ASK;
	s_first = 0;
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

	model_t m;
	build( &m );
	if ( s_drawnValid && memcmp( &m, &s_drawn, sizeof( m ) ) == 0 )
		return; // no change: no drawing
	memset( s_back.px, 0, sizeof( s_back.px ) );
	if ( m.screen == SCR_SETVI )
		draw_setvi( &s_back, &m );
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
