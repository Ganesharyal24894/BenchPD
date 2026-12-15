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
//   A press edits the focused value in a rounded white box; the next
//   press saves it at once, and so do 2 s with no turn (D33, D63). A hold
//   cancels the edit (D63). In the list a hold goes home.
// - Scan charger: rounded inverted heading, then one row per PDO with a
//   pointer on the focused row, 5 rows, a scroll bar for more (D45); or a
//   centred status text. While the screen is open it scans again 3 s
//   after each answer or time-out (owner); a later scan updates the list
//   in place and a failed later scan keeps the last list.
// - Presets (canvas version 1797184179-5a20, D51-D53): a list of 10
//   slots (the focused row 18 px with a 2x V, 5 rows, a scroll bar), then
//   an action list (Use, Save) with the slot text and the value that Save
//   stores, or a refusal text.
// - Readback (D54-D56): "Show on home" and "Check", then the result of
//   the last check. On home, with "Show on home" on, a check each 1 s and
//   the measured V and I with an M (or CL) tag when the charger gives them.
// - Dim (D57): panel_dim() after 60 s with no turn or press; the first
//   turn or press while dimmed only wakes.
// - Full-screen home (D58, canvas home-full-*): 5 s after the last turn or
//   press on home the menu row hides; home then uses all 64 rows with
//   11x27 digits. The first turn or press while it is hidden only shows
//   the row.
// Encoder (D62, owner): one click right = next item or row (down), one
// click left = previous item or row (up); both wrap. Edit mode: right =
// one step up, left = one step down. Press = open, edit, switch, run or
// save. Hold = home (from the preset actions: the Presets list).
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
#define SCR_PRESETS 4
#define SCR_PRE_ACT 5
#define SCR_READBACK 6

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
#define PRE_ROWS  5  // Presets list: rows that show (1 focused + 4)
#define PRE_TRACK 48 // Presets scroll bar track, from y 11

// Preset refusal texts (D52), one table as s_msgText.
static const char *const s_preText[] = { "", "slot is empty", "outside user limits", "charger cannot do it",
	"charger has no PPS", "no charger yet" };
#define PRE_TEXT_MS 3000u // a refusal text shows this long (or to the next turn or press)
#define RB_POLL_MS  1000u // home poll: 1 s after the end of the last check (D56)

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
static void presets_open( uint32_t now );
static void readback_open( uint32_t now );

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
	{ "Presets", presets_open },
	{ "Readback", readback_open },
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
	uint8_t mtag;   // home: 0, 1 = M (measured), 2 = CL (D56)
	uint8_t full;   // home: the menu row is hidden: full layout (D58)
	uint8_t slot;   // Presets action list: slot
	uint8_t show;   // Readback: "Show on home" on
	uint8_t nres;   // Readback: result lines
	uint16_t na;    // Presets list: n/a flag of each slot (bit k)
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
	preset_t pre[PRESET_N];   // Presets list: the slots
	char info[VIEW_MAX + 1];  // Presets action list: slot text
	char bottom[24];          // Presets action list: "now ..." or a refusal text
	char res[3][VIEW_MAX + 1]; // Readback: result lines
} model_t;

static gfx_t s_front; // what the display shows
static gfx_t s_back;  // the panel draws here
static model_t s_drawn; // model of the front buffer
static bool s_drawnValid;

static uint8_t s_screen;
static uint8_t s_cursor;

static uint16_t s_mv;        // set point shown; in an edit one of them is edited
static uint16_t s_ma;
static uint16_t s_cMv;       // saved values that go to the policy
static uint16_t s_cMa;
static bool s_pendMv;        // s_cMv is not accepted yet (BUSY)
static bool s_pendMa;        // s_cMa is not accepted yet (BUSY)
static int s_lastResult;     // result of the last commit (PE_REQ_*)
static uint32_t s_resActive; // contract RDO at that commit
static uint32_t s_resTarget; // target RDO at that commit
static uint32_t s_resCaps;   // Source_Capabilities count at that commit

// Navigation model A (D32, D33).
static uint8_t s_focus;      // focused row
static bool s_edit;          // edit mode
static bool s_dropPress;     // drop all events until the switch is up
static bool s_dropTurn;      // drop turns until a gap of PANEL_TURN_GAP_MS (D64)
static uint32_t s_turnMs;    // time of the last turn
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

static uint8_t s_pFirst;     // Presets list: first slot that shows
static uint8_t s_slot;       // Presets action list: slot
static uint8_t s_aFocus;     // Presets action list: 0 = Use, 1 = Save
static uint8_t s_preMsg;     // refusal text (s_preText index), 0: none
static uint32_t s_preMsgMs;  // time of that text
static bool s_usePending;    // a Use is not accepted yet (BUSY)
static uint8_t s_useSlot;

static bool s_rbAsk;         // a check from the Readback screen is due (BUSY: again)
static bool s_rbAbsent;      // the support is known to be absent: no home poll
static uint8_t s_rbTimeouts; // timeouts in a row
static int s_rbPrev;         // ctl_readback_result() in the last pass
static uint32_t s_rbEndMs;   // end of the last check
static uint32_t s_rbCaps;    // capsRx: new capabilities restart the poll
static uint8_t s_rbUser;     // ctl_readback_user_count(): a user check restarts it

static uint32_t s_rowMs;     // home: last key activity or entry (D58)
static bool s_rowHidden;     // home: the menu row is hidden (full layout)
static uint32_t s_actMs;     // last key activity or wake event (D57)
static bool s_dim;
static uint32_t s_hrSeen;    // hardResetRx + hardResetTx seen
static uint32_t s_rejSeen;   // reject count seen
static int s_resSeen;        // s_lastResult seen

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

// Cut *ma to the highest current at mv (D3). It never goes up. No change
// when mv is outside the range: ctl_set_pps() then refuses the pair.
static void cut_ma( uint16_t mv, uint16_t *ma )
{
	uint16_t lim = max_ma( mv );
	if ( lim && *ma > lim )
		*ma = lim;
}

// Move *pmv by one step of PANEL_STEP_MV (dir 1 or -1) inside the effective
// range. Skip voltages that no APDO covers. Return true if the value changed.
static bool step_mv( uint16_t *pmv, int dir )
{
	pps_range_t r;
	range( &r );
	if ( !r.any )
		return false;
	int32_t mv = *pmv;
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
	if ( mv == (int32_t)*pmv )
		return false;
	*pmv = (uint16_t)mv;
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

// The set point in force: the policy engine target, so a shell "set", "5v"
// or a preset counts. No PPS target: the start value (D2) inside the
// effective range. A saved value that still waits (BUSY) replaces its field.
static void in_force( uint16_t *mv, uint16_t *ma )
{
	const pe_t *pe = ctl_pe();
	pps_range_t r;
	range( &r );
	if ( pe->target.kind == CT_PPS )
	{
		*mv = pe->target.mv;
		*ma = pe->target.ma;
	}
	else
	{
		*mv = START_MV;
		*ma = START_MA;
		if ( r.any )
		{
			if ( *mv > r.maxMv )
				*mv = r.maxMv;
			if ( *mv < r.minMv )
				*mv = r.minMv;
			// In a gap between two APDOs: the next covered voltage.
			if ( !max_ma( *mv ) && !step_mv( mv, 1 ) )
				(void)step_mv( mv, -1 );
			cut_ma( *mv, ma );
		}
	}
	if ( s_pendMa )
		*ma = s_cMa;
	if ( s_pendMv )
	{
		*mv = s_cMv;
		cut_ma( *mv, ma );
	}
}

// Show the set point in force. In a Set V/I edit, the edited field keeps its
// value; the other field shows the value that a save would send now (D69).
static void follow_target( void )
{
	uint16_t mv, ma;
	in_force( &mv, &ma );
	bool edit = s_screen == SCR_SETVI && s_edit;
	if ( !edit || s_focus != 0 )
		s_mv = mv;
	if ( !edit || s_focus == 0 )
	{
		s_ma = ma;
		if ( edit )
			cut_ma( s_mv, &s_ma );
	}
}

// The saved field goes to the policy with the other field in force now; BUSY:
// try again in the next pass, also on other screens (D18, D33, D69).
static void commit( void )
{
	if ( !s_pendMv && !s_pendMa )
		return;
	uint16_t mv, ma;
	in_force( &mv, &ma );
	ctl_set_t r;
	int res = ctl_set_pps( mv, ma, &r );
	if ( res == PE_REQ_BUSY )
		return; // negotiation in progress: try again in the next pass
	s_pendMv = false;
	s_pendMa = false;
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

static void presets_open( uint32_t now )
{
	(void)now;
	s_screen = SCR_PRESETS;
	s_focus = 0;
	s_pFirst = 0;
}

static void readback_open( uint32_t now )
{
	(void)now;
	s_screen = SCR_READBACK;
	s_focus = 0;
}

// Presets list scroll (D51, as D45): the focused slot always shows.
static void pre_scroll( void )
{
	if ( s_focus > s_pFirst + PRE_ROWS - 1u )
		s_pFirst = (uint8_t)( s_focus - ( PRE_ROWS - 1u ) );
	if ( s_focus < s_pFirst )
		s_pFirst = s_focus;
}

// The refusal text of a preset recall (D52).
static uint8_t pre_text( const ctl_set_t *r )
{
	switch ( r->result )
	{
	case CTL_PRESET_EMPTY: return 1;
	case PE_REQ_NO_CAPS: return 5;
	case PE_REQ_REV20: return 4;
	default: break;
	}
	if ( r->sel.result == SEL_LIMIT )
		return 2;
	return r->sel.result == SEL_NO_PPS ? 4 : 3;
}

// Use (D51, D52): accepted -> home; BUSY -> again in the next pass; a
// refusal shows on the action list.
static void use_step( uint32_t now )
{
	if ( !s_usePending )
		return;
	ctl_set_t r;
	int res = ctl_preset_use( s_useSlot, &r );
	if ( res == PE_REQ_BUSY )
		return;
	s_usePending = false;
	if ( s_screen != SCR_PRE_ACT )
		return;
	if ( res == PE_REQ_OK || res == PE_REQ_SAME )
		s_screen = SCR_HOME;
	else
	{
		s_preMsg = pre_text( &r );
		s_preMsgMs = now;
	}
}

// Readback (D54, D56): the end of each check, the check from the Readback
// screen, the home poll.
static void rb_step( uint32_t now )
{
	const pe_t *pe = ctl_pe();
	int res = ctl_readback_result();
	if ( pe->c.capsRx != s_rbCaps || ctl_readback_user_count() != s_rbUser )
	{
		// New capabilities or a user check (panel or shell): poll again.
		s_rbCaps = pe->c.capsRx;
		s_rbUser = ctl_readback_user_count();
		s_rbAbsent = false;
		s_rbTimeouts = 0;
	}
	if ( s_rbPrev == CTL_RB_CHECKING && res != CTL_RB_CHECKING )
	{
		s_rbEndMs = now;
		s_rbTimeouts = res == CTL_RB_TIMEOUT ? (uint8_t)( s_rbTimeouts + 1u ) : 0u;
		if ( res == CTL_RB_NOT_SUP || s_rbTimeouts >= 3u ||
			( res == CTL_RB_DATA && pe->ppsSt.vRaw == PPS_ST_V_NONE && pe->ppsSt.iRaw == PPS_ST_I_NONE ) )
			s_rbAbsent = true;
	}
	if ( s_rbAsk )
	{
		if ( ctl_readback_check() != PE_REQ_BUSY )
			s_rbAsk = false;
		res = ctl_readback_result();
	}
	else if ( s_screen == SCR_HOME && ctl_readback_show() && pe->active.kind == CT_PPS && !s_rbAbsent &&
		res != CTL_RB_CHECKING && (uint32_t)( now - s_rbEndMs ) >= RB_POLL_MS )
	{
		(void)ctl_readback_check(); // BUSY: again in the next pass
		res = ctl_readback_result();
	}
	s_rbPrev = res;
}

// A manual check (Readback screen): the home poll may start again.
static void rb_ask( void )
{
	s_rbAsk = true;
	ctl_readback_user(); // rb_step() starts the home poll again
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

// Row or item after some clicks: right = next (down), left = previous
// (up), with wrap (D62).
static uint8_t wrap_step( uint8_t row, uint8_t n, int steps )
{
	int r = ( row + steps ) % n;
	return (uint8_t)( r < 0 ? r + n : r );
}

// The event that woke the display, showed the menu row or ended a refusal
// text does nothing else, and neither does the rest of that gesture (D64):
// a turn ends after a gap, a press at the release.
static void drop_gesture( const key_ev_t *ev )
{
	if ( ev->kind == KEV_TURN )
		s_dropTurn = true;
	else
		s_dropPress = true;
}

static void key_menu( const key_ev_t *ev, uint32_t now )
{
	if ( ev->kind == KEV_TURN )
		s_cursor = wrap_step( s_cursor, (uint8_t)MENU_N, ev->steps );
	else if ( ev->kind == KEV_SHORT )
		s_menu[s_cursor].open( now );
}

// Edit entry on the focused value row (D32, D33).
static void edit_start( uint32_t now )
{
	s_saveMs = now;
	if ( s_screen == SCR_SETVI )
	{
		follow_target(); // before s_edit: both fields take the value in force
		s_startMv = s_mv;
		s_startMa = s_ma;
	}
	else
		s_lim = *ctl_user_limits();
	s_edit = true;
}

// Edit end, a press or 2 s after the last turn: save, back to list mode.
static void edit_save( void )
{
	s_edit = false;
	if ( s_screen == SCR_SETVI )
	{
		// Only the edited field is saved (D69). An end value equal to the
		// start value commits nothing (D34).
		if ( s_focus == 0 && s_mv != s_startMv )
		{
			s_cMv = s_mv;
			s_pendMv = true;
		}
		else if ( s_focus != 0 && s_ma != s_startMa )
		{
			s_cMa = s_ma;
			s_pendMa = true;
		}
		commit();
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

// Edit end with a hold (D63): nothing is sent or saved, the old value
// shows again (follow_target()). A BUSY save of an earlier edit stays.
static void edit_cancel( void )
{
	s_edit = false;
}

// A turn in edit mode: the single step, once per click, up to the end of
// the range.
static void edit_turn( int steps )
{
	int dir = steps > 0 ? 1 : -1;
	for ( int n = steps * dir; n > 0; n-- )
	{
		bool changed;
		if ( s_screen == SCR_LIMITS )
			changed = step_limit( s_focus, dir );
		else
			changed = s_focus ? step_ma( dir ) : step_mv( &s_mv, dir );
		if ( !changed )
			return;
	}
}

// Set V/I (2 rows) and Limits (4 rows), navigation model A (D32, D62).
static void key_list( const key_ev_t *ev, uint32_t now )
{
	if ( s_edit )
	{
		if ( ev->kind == KEV_SHORT )
			edit_save();
		else if ( ev->kind == KEV_LONG )
			edit_cancel();
		else
		{
			s_saveMs = now;
			edit_turn( ev->steps );
		}
		return;
	}
	if ( ev->kind == KEV_TURN )
		s_focus = wrap_step( s_focus, s_screen == SCR_SETVI ? 2u : LIM_ROWS, ev->steps );
	else if ( ev->kind == KEV_LONG )
	{
		// Leaving Limits after a failed flash write: try the save again.
		if ( s_screen == SCR_LIMITS && settings_state() == SET_FAILED )
			ctl_set_limits( ctl_user_limits() );
		s_screen = SCR_HOME;
	}
	else if ( s_screen == SCR_LIMITS && s_focus == 0 )
	{
		// The switch changes at once (no edit mode).
		pps_user_t u = *ctl_user_limits();
		u.on = !u.on;
		ctl_set_limits( &u );
	}
	else
		edit_start( now );
}

// Presets list (D51): turn = slot, press = action list, hold = home.
static void key_presets( const key_ev_t *ev )
{
	if ( ev->kind == KEV_TURN )
	{
		s_focus = wrap_step( s_focus, PRESET_N, ev->steps );
		pre_scroll();
	}
	else if ( ev->kind == KEV_LONG )
		s_screen = SCR_HOME;
	else
	{
		s_screen = SCR_PRE_ACT;
		s_slot = s_focus;
		s_aFocus = 0; // opens on Use
		s_preMsg = 0;
	}
}

// Presets action list (D51): turn = Use / Save, press = run it, hold = the
// list on the same slot.
static void key_pre_act( const key_ev_t *ev, uint32_t now )
{
	if ( s_preMsg )
	{
		// A turn or press only ends a refusal text (D52, D64).
		s_preMsg = 0;
		drop_gesture( ev );
		return;
	}
	if ( ev->kind == KEV_TURN )
	{
		s_aFocus = wrap_step( s_aFocus, 2, ev->steps );
		return;
	}
	if ( ev->kind == KEV_SHORT && s_aFocus == 0 )
	{
		s_usePending = true;
		s_useSlot = s_slot;
		use_step( now );
		return;
	}
	if ( ev->kind == KEV_SHORT )
		(void)ctl_preset_save( s_slot );
	s_screen = SCR_PRESETS;
	s_focus = s_slot;
	pre_scroll();
}

// Readback menu (D56): turn = row, press on row 1 = the switch (on also
// starts a check), on row 2 = one check; hold = home.
static void key_readback( const key_ev_t *ev )
{
	if ( ev->kind == KEV_TURN )
		s_focus = wrap_step( s_focus, 2, ev->steps );
	else if ( ev->kind == KEV_LONG )
		s_screen = SCR_HOME;
	else if ( s_focus == 0 )
	{
		bool on = !ctl_readback_show();
		ctl_set_readback_show( on );
		if ( on )
			rb_ask();
	}
	else
		rb_ask();
}

// Scan list (D45): turn = row, a press does nothing, hold = home.
static void key_scan( const key_ev_t *ev )
{
	if ( ev->kind == KEV_LONG )
	{
		s_screen = SCR_HOME;
		return;
	}
	uint8_t n = scan_rows();
	if ( ev->kind != KEV_TURN || n == 0 )
		return;
	s_focus = wrap_step( s_focus, n, ev->steps );
	scan_clamp( n );
}

void panel_key( const key_ev_t *ev, uint32_t now )
{
	s_actMs = now; // key activity (D57, D58)
	s_rowMs = now;
	bool wake = s_dim || s_rowHidden;
	s_dim = false;
	s_rowHidden = false;
	if ( ev->kind == KEV_TURN )
	{
		if ( (uint32_t)( now - s_turnMs ) >= PANEL_TURN_GAP_MS )
			s_dropTurn = false; // a new turn
		s_turnMs = now;
	}
	else
		s_dropTurn = false; // a press is a new gesture: the dropped turn is over
	if ( wake )
	{
		// The first turn or press while dimmed or with the home row hidden
		// only wakes and shows the row (D57, D58).
		drop_gesture( ev );
		return;
	}
	if ( s_dropPress || ( s_dropTurn && ev->kind == KEV_TURN ) )
		return;
	switch ( s_screen )
	{
	case SCR_PRESETS:
		key_presets( ev );
		break;
	case SCR_PRE_ACT:
		key_pre_act( ev, now );
		break;
	case SCR_READBACK:
		key_readback( ev );
		break;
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

// Ink width of a 5x7 text: the last character cell has 1 blank column.
static uint8_t ink_w( const char *t )
{
	return (uint8_t)( gfx_text_w( t ) - 1u );
}

// Home tag (render.c tag()): rounded inverted box, 9 px high, dark text 1
// px below the top, centred on its ink.
static void tag( gfx_t *g, uint8_t x, uint8_t y, uint8_t w, const char *t )
{
	gfx_fill_round( g, x, y, w, 9 );
	gfx_text( g, (uint8_t)( x + ( w - ink_w( t ) ) / 2u ), (uint8_t)( y + 1u ), t, false );
}

// Full-screen home (D58, render.c home_full() with 11x27 digits): V at
// y 1, I at y 36; the state block at y 2, 11, 20 and the range at y 41,
// 50 in the right column, the rule at y 31; tags beside I: M or CL at
// y 39, L at y 51.
static void draw_home_full( gfx_t *g, const model_t *m, const char *v, const char *i )
{
	gfx_seg7_h( g, DX, 1, v, true, GFX_SEG7_H27 );
	gfx_seg7_h( g, DX, 36, i, true, GFX_SEG7_H27 );
	gfx_text( g, RX, 2, m->st, true );
	gfx_text( g, RX, 11, m->cv, true );
	gfx_text( g, RX, 20, m->ci, true );
	gfx_fill( g, RX, 31, GFX_W - RX, 1, true );
	gfx_text( g, RX, 41, m->r1, true );
	gfx_text( g, RX, 50, m->r2, true );
	if ( m->mtag == 2u )
		tag( g, 58, 39, 15, "CL" );
	else if ( m->mtag )
		tag( g, 61, 39, 9, "M" );
	if ( m->tag )
		tag( g, 61, 51, 9, "L" );
}

static void draw_home( gfx_t *g, const model_t *m )
{
	char v[VIEW_MAX + 1], i[VIEW_MAX + 1];
	view_volts( m->mv, v );
	view_amps( m->ma, i );
	if ( m->full )
	{
		draw_home_full( g, m, v, i );
		return;
	}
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
	// M or CL (D56) in the top slot beside I; the L tag then goes to the
	// bottom slot. Alone, the L tag (D39) is 9 x 11 at x 61-69, y 32-42.
	if ( m->mtag == 2u )
		tag( g, 58, 28, 15, "CL" );
	else if ( m->mtag )
		tag( g, 61, 28, 9, "M" );
	if ( m->tag && m->mtag )
		tag( g, 61, 38, 9, "L" );
	else if ( m->tag )
	{
		gfx_fill_round( g, 61, 32, 9, 11 );
		gfx_text( g, 63, 34, "L", false );
	}
}

// Presets list (render.c presets_list()).
static void draw_presets( gfx_t *g, const model_t *m )
{
	heading( g, "Presets" );
	uint8_t y = 11, vis = 0;
	for ( uint8_t k = m->first; k < PRESET_N; k++ )
	{
		char no[4], v[VIEW_MAX + 1], i[VIEW_MAX + 1];
		no[0] = k + 1u >= 10u ? '1' : (char)( '1' + k );
		no[1] = k + 1u >= 10u ? '0' : 0;
		no[2] = 0;
		const preset_t *p = &m->pre[k];
		if ( p->mv )
			view_volts( p->mv, v );
		else
			strcpy( v, "--" );
		view_amps( p->ma, i );
		bool na = ( m->na >> k ) & 1u;
		uint8_t h = k == m->focus ? 18u : 8u;
		if ( y + h - 1u > GFX_H - 1u )
			break;
		uint8_t nx = (uint8_t)( 16u - ink_w( no ) + 1u );
		if ( k == m->focus )
		{
			gfx_pointer( g, 0, (uint8_t)( y + 8u ) );
			gfx_text( g, nx, (uint8_t)( y + 5u ), no, true );
			gfx_text2( g, 20, (uint8_t)( y + 2u ), v, true );
			if ( p->mv )
				gfx_text( g, 93, (uint8_t)( y + 2u ), i, true );
			if ( na )
				gfx_text( g, 93, (uint8_t)( y + 10u ), "n/a", true );
			y = (uint8_t)( y + 19u );
		}
		else
		{
			gfx_text( g, nx, y, no, true );
			gfx_text( g, (uint8_t)( 59u - ink_w( v ) + 1u ), y, v, true );
			if ( p->mv )
				gfx_text( g, 66, y, i, true );
			if ( na )
				gfx_text( g, 102, y, "n/a", true );
			y = (uint8_t)( y + 8u );
		}
		vis++;
	}
	for ( uint8_t t = 0; t < PRE_TRACK; t += 2u )
		gfx_fill( g, 126, (uint8_t)( 11u + t ), 1, 1, true );
	uint8_t th = (uint8_t)( PRE_TRACK * vis / PRESET_N );
	if ( th < THUMB_MIN )
		th = THUMB_MIN;
	uint8_t ty = (uint8_t)( 11u + ( PRE_TRACK - th ) * m->first / ( PRESET_N - vis ) );
	gfx_fill( g, 125, ty, 3, th, true );
}

// Two rows from y with the focused row 18 px at 2x (render.c
// presets_actions() and readback_menu() "Check"); return the next y.
static uint8_t act_row( gfx_t *g, uint8_t y, const char *t, bool focus, uint8_t gap )
{
	if ( focus )
	{
		gfx_pointer( g, 0, (uint8_t)( y + 8u ) );
		gfx_text2( g, 6, (uint8_t)( y + 2u ), t, true );
		return (uint8_t)( y + 19u );
	}
	gfx_text( g, 6, y, t, true );
	return (uint8_t)( y + gap );
}

// Presets action list (render.c presets_actions()).
static void draw_pre_act( gfx_t *g, const model_t *m )
{
	char head[12] = "Preset ";
	head[7] = m->slot + 1u >= 10u ? '1' : (char)( '1' + m->slot );
	head[8] = m->slot + 1u >= 10u ? '0' : 0;
	head[9] = 0;
	heading( g, head );
	gfx_text( g, centre_ink( m->info ), 12, m->info, true );
	uint8_t y = act_row( g, 22, "Use", m->focus == 0, 8 );
	(void)act_row( g, y, "Save", m->focus == 1, 8 );
	gfx_text( g, centre_ink( m->bottom ), 55, m->bottom, true );
}

// Readback menu (render.c readback_menu()).
static void draw_readback( gfx_t *g, const model_t *m )
{
	heading( g, "Readback" );
	const char *show = m->show ? "on" : "off";
	uint8_t y = 11;
	if ( m->focus == 0 )
	{
		gfx_pointer( g, 0, (uint8_t)( y + 8u ) );
		gfx_text( g, 6, (uint8_t)( y + 5u ), "Show on home", true );
		uint8_t iw = (uint8_t)( gfx_text2_w( show ) - 2u );
		gfx_text2( g, (uint8_t)( 124u - iw + 1u ), (uint8_t)( y + 2u ), show, true );
		y = (uint8_t)( y + 19u );
	}
	else
	{
		gfx_text( g, 6, y, "Show on home", true );
		gfx_text( g, (uint8_t)( 124u - ink_w( show ) + 1u ), y, show, true );
		y = (uint8_t)( y + 8u );
	}
	y = act_row( g, y, "Check", m->focus == 1, 9 );
	// The result lines, centred in the free rows, 9 px pitch.
	uint8_t block = (uint8_t)( 9u * ( m->nres - 1u ) + 7u );
	uint8_t ry = (uint8_t)( y + ( GFX_H - y - block ) / 2u );
	for ( uint8_t k = 0; k < m->nres; k++, ry = (uint8_t)( ry + 9u ) )
		gfx_text( g, centre_ink( m->res[k] ), ry, m->res[k], true );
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
	const char *hint = m->edit ? "saves after 2 s" : "press: edit";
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
static void build( model_t *m, uint32_t now )
{
	memset( m, 0, sizeof( *m ) ); // padding too: models compare with memcmp()
	m->screen = s_screen;
	const pe_t *pe = ctl_pe();
	if ( s_screen == SCR_PRESETS )
	{
		m->focus = s_focus;
		m->first = s_pFirst;
		for ( uint8_t k = 0; k < PRESET_N; k++ )
		{
			m->pre[k] = *ctl_preset( k );
			if ( ctl_preset_na( k ) )
				m->na = (uint16_t)( m->na | ( 1u << k ) );
		}
		return;
	}
	if ( s_screen == SCR_PRE_ACT )
	{
		m->focus = s_aFocus;
		m->slot = s_slot;
		const preset_t *p = ctl_preset( s_slot );
		view_preset( p->mv, p->ma, ctl_preset_na( s_slot ), m->info );
		if ( s_preMsg )
			strcpy( m->bottom, s_preText[s_preMsg] );
		else
		{
			uint16_t mv, ma;
			(void)ctl_save_value( &mv, &ma );
			view_now( mv, ma, m->bottom );
		}
		return;
	}
	if ( s_screen == SCR_READBACK )
	{
		m->focus = s_focus;
		m->show = ctl_readback_show();
		m->nres = view_check( ctl_readback_result(), &pe->ppsSt, pe->ppsStClSeen, m->res );
		return;
	}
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
	m->full = s_rowHidden;
	m->tag = limit_tag();
	// Measured digits (D56): "Show on home" on and fresh V and I data.
	uint32_t mmv;
	uint16_t mma;
	bool cl;
	if ( ctl_readback_show() && ctl_readback_fresh( now, &mmv, &mma, &cl ) )
	{
		m->mv = mmv > 65535u ? 65535u : (uint16_t)mmv; // the display text stops at 65.53 V
		m->ma = mma;
		m->mtag = cl ? 2u : 1u;
	}
	view_range( &r, m->r1, m->r2 );
	view_contract( pe, s_lastResult, m->st, m->cv, m->ci );
}

// ------------------------------------------------------------ API

void panel_init( uint32_t now )
{
	gfx_init( &s_front );
	s_drawnValid = false;
	s_screen = SCR_HOME;
	s_cursor = 0;
	s_focus = 0;
	s_edit = false;
	s_dropPress = false;
	s_dropTurn = false;
	s_turnMs = now;
	s_wasDown = false;
	s_pendMv = false;
	s_pendMa = false;
	s_lastResult = PE_REQ_OK;
	s_scan = SCAN_ASK;
	s_first = 0;
	s_pFirst = 0;
	s_preMsg = 0;
	s_usePending = false;
	s_rbAsk = false;
	s_rbAbsent = false;
	s_rbTimeouts = 0;
	s_rbPrev = ctl_readback_result();
	s_rbEndMs = now - RB_POLL_MS;
	s_rbCaps = ctl_pe()->c.capsRx;
	s_rbUser = ctl_readback_user_count();
	s_actMs = now;
	s_dim = false;
	s_rowMs = now; // at boot the row shows, then hides after 5 s
	s_rowHidden = false;
	s_hrSeen = ctl_pe()->c.hardResetRx + ctl_pe()->c.hardResetTx;
	s_rejSeen = ctl_pe()->c.reject;
	s_resSeen = PE_REQ_OK;
	follow_target();
}

// Home menu row (D58): it hides PANEL_ROW_MS after the last key activity
// on home or the entry to home. The first press while it is hidden only
// shows it (the rest of that press is dropped, as the dim wake); a turn
// does the same in panel_key().
static void row_step( uint32_t now, bool down )
{
	if ( s_screen != SCR_HOME )
	{
		s_rowMs = now; // the 5 s start at the entry to home
		s_rowHidden = false;
		return;
	}
	if ( down )
	{
		if ( s_rowHidden && !s_wasDown )
			s_dropPress = true;
		s_rowHidden = false;
		s_rowMs = now;
	}
	if ( (uint32_t)( now - s_rowMs ) >= PANEL_ROW_MS )
		s_rowHidden = true;
}

// Dim (D57): key activity and the wake events restart the 60 s.
static void dim_step( uint32_t now, bool down )
{
	const pe_t *pe = ctl_pe();
	if ( down )
	{
		if ( s_dim && !s_wasDown )
			s_dropPress = true; // the first press while dimmed only wakes
		s_actMs = now;
	}
	uint32_t hr = pe->c.hardResetRx + pe->c.hardResetTx;
	if ( hr != s_hrSeen || pe->c.reject != s_rejSeen )
		s_actMs = now;
	s_hrSeen = hr;
	s_rejSeen = pe->c.reject;
	// The home word "REFUSED" (a BUSY retry can give it late).
	if ( s_lastResult != s_resSeen && s_lastResult != PE_REQ_OK )
		s_actMs = now;
	s_resSeen = s_lastResult;
	s_dim = (uint32_t)( now - s_actMs ) >= PANEL_DIM_MS;
}

void panel_step( uint32_t now )
{
	// Save timer (D33): it restarts when the switch goes up and never ends
	// while the switch is down.
	bool down = keys_any_down();
	dim_step( now, down );
	row_step( now, down );
	if ( !down )
		s_dropPress = false;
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
	use_step( now );
	if ( s_preMsg && (uint32_t)( now - s_preMsgMs ) >= PRE_TEXT_MS )
		s_preMsg = 0;
	if ( s_screen == SCR_SCAN )
		scan_step( now );
	rb_step( now );
	follow_target();

	model_t m;
	build( &m, now );
	if ( s_drawnValid && memcmp( &m, &s_drawn, sizeof( m ) ) == 0 )
		return; // no change: no drawing
	gfx_clear( &s_back ); // 4 bytes at a time
	if ( m.screen == SCR_SETVI )
		draw_setvi( &s_back, &m );
	else if ( m.screen == SCR_LIMITS )
		draw_limits( &s_back, &m );
	else if ( m.screen == SCR_SCAN )
		draw_scan( &s_back, &m );
	else if ( m.screen == SCR_PRESETS )
		draw_presets( &s_back, &m );
	else if ( m.screen == SCR_PRE_ACT )
		draw_pre_act( &s_back, &m );
	else if ( m.screen == SCR_READBACK )
		draw_readback( &s_back, &m );
	else
		draw_home( &s_back, &m );
	gfx_sync( &s_front, &s_back );
	s_drawn = m;
	s_drawnValid = true;
}

bool panel_dim( void )
{
	return s_dim;
}

gfx_t *panel_gfx( void )
{
	return &s_front;
}
