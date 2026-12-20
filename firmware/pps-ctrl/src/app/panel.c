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
// - Set V/I (navigation model A, D32): two values. A press edits the
//   focused value in a rounded white box; the next press saves it at once,
//   and so do 3 s with no turn when the value would be sent (D33, D63).
//   A bar above the range line fills during those 3 s. The same value
//   sends nothing and shows no bar. A hold cancels the edit (D63).
//   In the list a hold goes home.
// - Limits, Scan charger, Presets and Readback: a heading, then at most
//   3 rows at y 12, 30 and 48. Each row is 16 px, 2x text. The focused
//   row is white with dark text. A list of more than 3 items scrolls and
//   draws a thumb; the text stops before the thumb. An edited Limits
//   value sits in a dark rounded box on the white row.
// - Scan charger: one row per PDO, or a centred status text. A press on
//   a fixed row requests that voltage and current. A press on a PPS row
//   requests that profile's minimum voltage and its current. User limits
//   refuse the whole row. An accepted row shows "PD profile was set to"
//   and the voltage and current. ok is a white box. A press on it closes
//   the note and the list stays.
//   The active contract sends nothing. While the screen is open it scans again 3 s
//   after each answer or time-out (owner); a later scan updates the list
//   in place and a failed later scan keeps the last list.
// - Presets (D51-D53): 10 slots, then an action list (Use, Save) with the
//   slot text and the value that Save stores, or a refusal text.
// - Readback (D54-D56): opening the screen starts one Get_PPS_Status.
//   "Show on home" shows when the charger gives a voltage or a current.
//   Not_Supported, or a reply with neither, shows "No V/I measurement"
//   and no "Show on home" row. On home, with "Show on home" on, a check
//   each 1 s. A present measured field replaces that set point. The
//   missing field stays the set point. M (or CL) marks a measured field.
// - Dim (D57): panel_dim() after 60 s with no turn or press; the first
//   turn or press while dimmed only wakes.
// - Full-screen home (D58, canvas home-full-*): 5 s after the last turn or
//   press on home the menu row hides; home then uses all 64 rows with
//   11x27 digits. The first turn or press while it is hidden only shows
//   the row.
// - Splash: the badge, then home. A knob held at power-up adds Developer
//   Mode after the badge. Keys in the splash do nothing. The row time and
//   the dim time start when home appears.
// Encoder (D62, owner): one click right = next item or row (down), one
// click left = previous item or row (up); both wrap. Edit mode: right =
// one step up, left = one step down. Press = open, edit, switch, run or
// save. Hold = home (from the preset actions: the Presets list).
//
// Redraw (D28): the panel builds a screen model on each pass. Only when
// the model changes, it draws the full screen into a back buffer, then
// gfx_sync() copies the changed bytes into the front buffer. While a
// splash stroke moves, the mark changes about each 40 ms. Then it stays.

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
#define SCR_SPLASH 7

// Splash times from panel_init. The badge outline, jacks, holes and name
// use these starts. The badge is complete at BADGE_DONE_MS and stays to
// PANEL_SPLASH_MS.
#define OUT_MS 500
#define JACK1_AT 460
#define JACK2_AT 620
#define HOLE1_AT 860
#define HOLE2_AT 940
#define NAME_AT 1060
#define NAME_LEN_MS 460
#define BADGE_DONE_MS ( NAME_AT + NAME_LEN_MS )
#define JACK_LEN_MS 260
#define HOLE_LEN_MS 140
#define FRAME_MS 40
#define RING6_N 72
#define RING2_N 28
#define PHASE_BADGE 1
#define PHASE_DEV 2
#define OUTLINE_N( w, h ) ( 2 * ( w ) + 2 * ( h ) - 12 )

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
#define MENU_Y    56 // home menu row; Set V/I range line
#define SETVI_BAR_X 8
#define SETVI_BAR_Y 50
#define SETVI_BAR_W 112
#define SETVI_BAR_H 4
#define LIST_N    4  // list rows that show
#define LIST_Y0   12 // y of row 0; then 26, 40 and 54
#define LIST_RH   8  // 5x7 cell
#define LIST_PITCH 14 // cell plus a 6 px gap
#define LIST_X    6  // text, to the right of the arrow
#define THUMB_X   125 // thumb column; text stops before this
#define THUMB_MIN 6  // scroll bar thumb, lowest height
#define SCAN_ROWS LIST_N
#define LIM_ROWS  4  // Limits: switch, min V, max V, max I
#define PRE_ROWS  LIST_N

// Preset refusal texts (D52), one table as s_msgText.
static const char *const s_preText[] = { "", "slot is empty", "outside user limits", "charger cannot do it",
	"charger has no PPS", "no charger yet" };
#define PRE_TEXT_MS 3000u // a refusal text shows this long (or to the next turn or press)
#define RB_POLL_MS  1000u // home poll: 1 s after the end of the last check (D56)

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
static void rb_ask( void );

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
	uint8_t nomeas; // Readback: no V or I in the reply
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
	uint8_t pop;               // scan: 0 none, 1 set, else a refusal text
	uint16_t popMv;            // set note: voltage and current
	uint16_t popMa;
	uint8_t phase;             // splash: 0 none, PHASE_BADGE, PHASE_DEV
	uint16_t mark;             // badge: the draw time in ms
	uint8_t setBar;            // Set V/I: 0 hidden, else 1 + filled px
} model_t;

static gfx_t s_front; // what the display shows
static gfx_t s_back;  // the panel draws here
static model_t s_drawn; // model of the front buffer
static bool s_drawnValid;
static bool s_out; // a meter sample has been given
static uint32_t s_outSeq;
static uint32_t s_avgUv; // running mean, microvolts
static int32_t s_avgUa;  // running mean, microamperes
static uint16_t s_avgN;
static uint32_t s_avgT0;
static bool s_win;  // the average window has a start time
static bool s_have; // a finished average is on the large digits
static uint32_t s_showUv;
static int32_t s_showUa;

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
static uint8_t s_lFirst; // Limits: first row that shows
static bool s_scanWait;    // our Get_Source_Cap is open (SCR_WAIT)
static uint8_t s_scanLast; // SCR_* of the last scan of this open that ended
static bool s_haveList;    // a scan of this open gave capabilities
static uint32_t s_scanEndMs; // time when the last scan ended
static bool s_rowPend;       // a row press is not accepted yet (BUSY)
static uint8_t s_rowIdx;     // that row
static uint8_t s_pop;        // 0 none, 1 set, else s_preText index
static uint16_t s_popMv;
static uint16_t s_popMa;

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
static bool s_rbNoVi;        // the Readback screen had no V and no I

static uint32_t s_rowMs;     // home: last key activity or entry (D58)
static bool s_rowHidden;     // home: the menu row is hidden (full layout)
static uint32_t s_actMs;     // last key activity or wake event (D57)
static bool s_dim;
static uint32_t s_t0;        // panel_init time: the splash starts here
static bool s_knob;          // the knob was held at power-up
static bool s_home;          // the splash is over and home may show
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
	else if ( pe->target.kind == CT_FIXED && pe->target.mv != 0u &&
		!( pe->target.pos == 1u && pe->target.mv == START_MV ) )
	{
		// A scan row other than fixed 5 V PDO 1: show that profile.
		// Fixed 5 V stays the start value (D2).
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
	s_rowPend = false;
	s_pop = 0;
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
	s_lFirst = 0;
}

// The focused Limits row stays on screen.
static void lim_scroll( void )
{
	if ( s_focus > s_lFirst + LIST_N - 1u )
		s_lFirst = (uint8_t)( s_focus - ( LIST_N - 1u ) );
	if ( s_focus < s_lFirst )
		s_lFirst = s_focus;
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
	s_rbNoVi = false; // open on "Show on home" when that row is present
	rb_ask(); // one Get_PPS_Status, the same path as Check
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

// A row press: BUSY again next pass. The same contract shows no note.
// An accepted row shows the note until a press. A refusal shows its line.
static void scan_row_step( void )
{
	if ( !s_rowPend || s_screen != SCR_SCAN )
		return;
	ctl_set_t r;
	int res = ctl_set_row( s_rowIdx, &r );
	if ( res == PE_REQ_BUSY )
		return;
	s_rowPend = false;
	if ( res == PE_REQ_SAME )
		return;
	if ( res == PE_REQ_OK )
	{
		s_popMv = r.mv;
		s_popMa = r.ma;
		s_pop = 1;
		return;
	}
	s_pop = pre_text( &r );
}

// Not_Supported, or PPS_Status data with neither voltage nor current.
// A time-out is not this case.
static bool rb_no_vi( void )
{
	int res = ctl_readback_result();
	if ( res == CTL_RB_NOT_SUP )
		return true;
	if ( res != CTL_RB_DATA )
		return false;
	const pd_pps_status_t *st = &ctl_pe()->ppsSt;
	return st->vRaw == PPS_ST_V_NONE && st->iRaw == PPS_ST_I_NONE;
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
	// A reply with no V and no I leaves only Check. A later reading that
	// has a value puts the focus back on Check, not on "Show on home".
	if ( s_screen == SCR_READBACK )
	{
		bool no = rb_no_vi();
		if ( s_rbNoVi && !no && s_focus == 0 )
			s_focus = 1;
		if ( no )
			s_focus = 0;
		else if ( s_focus > 1u )
			s_focus = 1;
		s_rbNoVi = no;
	}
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

// The open Set V/I value differs from the value at edit entry, so a save
// sends a Request. The same value sends nothing (D34).
static bool setvi_sends( void )
{
	if ( !s_edit || s_screen != SCR_SETVI )
		return false;
	return s_focus == 0 ? s_mv != s_startMv : s_ma != s_startMa;
}

// Edit end, a press or the idle time after the last turn: save, back to list mode.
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
	{
		s_focus = wrap_step( s_focus, s_screen == SCR_SETVI ? 2u : LIM_ROWS, ev->steps );
		if ( s_screen == SCR_LIMITS )
			lim_scroll();
	}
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

// Readback menu: turn = row. Press on "Show on home" switches it (on also
// starts a check). Press on Check starts one check. Hold = home. With no
// measurement the only row is Check.
static void key_readback( const key_ev_t *ev )
{
	uint8_t n = rb_no_vi() ? 1u : 2u;
	if ( s_focus >= n )
		s_focus = 0;
	if ( ev->kind == KEV_TURN )
		s_focus = wrap_step( s_focus, n, ev->steps );
	else if ( ev->kind == KEV_LONG )
		s_screen = SCR_HOME;
	else if ( !rb_no_vi() && s_focus == 0 )
	{
		bool on = !ctl_readback_show();
		ctl_set_readback_show( on );
		if ( on )
			rb_ask();
	}
	else
		rb_ask();
}

// Scan list: turn = row, press = that profile, hold = home. On a note the
// only choice is ok: a press closes it and the list stays. A turn does
// nothing.
static void key_scan( const key_ev_t *ev )
{
	if ( ev->kind == KEV_LONG )
	{
		s_rowPend = false;
		s_pop = 0;
		s_screen = SCR_HOME;
		return;
	}
	if ( s_pop )
	{
		if ( ev->kind == KEV_SHORT )
			s_pop = 0;
		return;
	}
	uint8_t n = scan_rows();
	if ( ev->kind == KEV_TURN && n != 0 )
	{
		s_focus = wrap_step( s_focus, n, ev->steps );
		scan_clamp( n );
		return;
	}
	if ( ev->kind != KEV_SHORT || n == 0 || s_rowPend )
		return;
	s_rowIdx = s_focus;
	s_rowPend = true;
}

// End of the splash. Developer Mode is only for a knob held at power-up.
static uint32_t splash_ms( void )
{
	return s_knob ? PANEL_SPLASH_MS + PANEL_DEV_MS : PANEL_SPLASH_MS;
}

// Home is on the screen from this time. The row timer and the dim timer
// start here, not at panel_init.
static void home_enter( uint32_t now )
{
	if ( s_home )
		return;
	s_home = true;
	s_screen = SCR_HOME;
	s_actMs = now;
	s_rowMs = now;
	s_dim = false;
	s_rowHidden = false;
}

void panel_key( const key_ev_t *ev, uint32_t now )
{
	if ( !s_home )
	{
		// The badge and Developer Mode drop the event. It is not kept.
		if ( (uint32_t)( now - s_t0 ) < splash_ms() )
			return;
		home_enter( now );
	}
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

// y of list row i (0..2).
static uint8_t list_y( uint8_t i )
{
	return (uint8_t)( LIST_Y0 + (uint16_t)i * LIST_PITCH );
}

// 5x7 text that stops before maxX. A character that would cross maxX is not drawn.
static void text_fit( gfx_t *g, uint8_t x, uint8_t y, const char *s, uint8_t maxX )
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
		gfx_text( g, x, y, b, true );
}

// Add s to d when the whole field fits before maxX. Return false when it does not.
static bool fit_add( char *d, uint8_t *n, uint8_t cap, const char *s, uint8_t x, uint8_t maxX )
{
	uint8_t len = (uint8_t)strlen( s );
	if ( (uint16_t)*n + len >= cap )
		return false;
	if ( (uint16_t)x + ( (uint16_t)*n + len ) * 6u > maxX )
		return false;
	memcpy( d + *n, s, len );
	*n = (uint8_t)( *n + len );
	d[*n] = 0;
	return true;
}

// x of a right-aligned value. The ink ends 3 px before maxX so the edit
// box (2 px margin) stays before the thumb.
static uint8_t val_x( const char *val, uint8_t maxX )
{
	uint8_t iw = (uint8_t)( gfx_text_w( val ) - 1u );
	uint8_t end = (uint8_t)( maxX - 3u );
	return (uint8_t)( end - iw + 1u );
}

// Arrow on the focused row. The tip sits on the text row.
static void row_arrow( gfx_t *g, uint8_t y )
{
	gfx_pointer( g, 0, (uint8_t)( y + 3u ) );
}

// One list row. Focus is the arrow. The row itself stays dark.
static void row_text( gfx_t *g, uint8_t y, const char *s, bool focus, uint8_t maxX )
{
	text_fit( g, LIST_X, y, s, maxX );
	if ( focus )
		row_arrow( g, y );
}

// Label on the left, value on the right. A value open for edit is dark
// text in a white rounded box. The arrow stays.
static void row_pair( gfx_t *g, uint8_t y, const char *lab, const char *val, bool focus, bool edit, uint8_t maxX )
{
	uint8_t vx = val_x( val, maxX );
	text_fit( g, LIST_X, y, lab, vx );
	if ( focus )
		row_arrow( g, y );
	if ( edit )
	{
		uint8_t iw = (uint8_t)( gfx_text_w( val ) - 1u );
		gfx_fill_round( g, (uint8_t)( vx - 2u ), (uint8_t)( y - 1u ), (uint8_t)( iw + 4u ), 10 );
		gfx_text( g, vx, y, val, false );
	}
	else
		gfx_text( g, vx, y, val, true );
}

// Thumb for a list of more than LIST_N items. Track covers the rows.
static void draw_thumb( gfx_t *g, uint8_t n, uint8_t first, uint8_t vis )
{
	if ( vis == 0 || vis >= n )
		return;
	const uint8_t track = (uint8_t)( LIST_PITCH * ( LIST_N - 1u ) + LIST_RH );
	for ( uint8_t y = 0; y < track; y = (uint8_t)( y + 2u ) )
		gfx_fill( g, 126, (uint8_t)( LIST_Y0 + y ), 1, 1, true );
	uint8_t th = (uint8_t)( (uint16_t)track * vis / n );
	if ( th < THUMB_MIN )
		th = THUMB_MIN;
	uint8_t ty = (uint8_t)( LIST_Y0 + (uint16_t)( track - th ) * first / ( n - vis ) );
	gfx_fill( g, THUMB_X, ty, 3, th, true );
}

// Slot text that fits before maxX: number, voltage, then current and n/a
// when the whole field fits.
static void preset_line( char *d, uint8_t cap, uint8_t k, const preset_t *p, bool na, uint8_t maxX )
{
	char num[4], v[VIEW_MAX + 1], a[VIEW_MAX + 2];
	uint8_t n = 0;
	d[0] = 0;
	if ( k + 1u >= 10u )
	{
		num[0] = '1';
		num[1] = '0';
		num[2] = 0;
	}
	else
	{
		num[0] = (char)( '1' + k );
		num[1] = 0;
	}
	if ( p->mv )
		view_volts( p->mv, v );
	else
		strcpy( v, "--" );
	(void)fit_add( d, &n, cap, num, LIST_X, maxX );
	(void)fit_add( d, &n, cap, " ", LIST_X, maxX );
	(void)fit_add( d, &n, cap, v, LIST_X, maxX );
	if ( p->mv )
	{
		a[0] = ' ';
		view_amps( p->ma, a + 1 );
		(void)fit_add( d, &n, cap, a, LIST_X, maxX );
	}
	if ( na )
		(void)fit_add( d, &n, cap, " n/a", LIST_X, maxX );
}

// Presets list. 10 slots, 3 rows, a thumb.
static void draw_presets( gfx_t *g, const model_t *m )
{
	heading( g, "Presets" );
	uint8_t vis = 0;
	for ( uint8_t i = 0; i < LIST_N && m->first + i < PRESET_N; i++ )
	{
		uint8_t k = (uint8_t)( m->first + i );
		char line[28];
		preset_line( line, (uint8_t)sizeof line, k, &m->pre[k], ( m->na >> k ) & 1u, THUMB_X );
		row_text( g, list_y( i ), line, k == m->focus, THUMB_X );
		vis++;
	}
	draw_thumb( g, PRESET_N, m->first, vis );
}

// Presets action list. The slot line stays under the heading. Use and
// Save are normal rows with the arrow.
static void draw_pre_act( gfx_t *g, const model_t *m )
{
	char head[12] = "Preset ";
	head[7] = m->slot + 1u >= 10u ? '1' : (char)( '1' + m->slot );
	head[8] = m->slot + 1u >= 10u ? '0' : 0;
	head[9] = 0;
	heading( g, head );
	gfx_text( g, centre_ink( m->info ), 12, m->info, true );
	row_text( g, 24, "Use", m->focus == 0, GFX_W );
	row_text( g, 34, "Save", m->focus == 1, GFX_W );
	gfx_text( g, centre_ink( m->bottom ), 55, m->bottom, true );
}

// Result lines under the rows, 9 px pitch, centred when they fit.
static void draw_results( gfx_t *g, const model_t *m, uint8_t y0 )
{
	if ( m->nres == 0 )
		return;
	uint8_t block = (uint8_t)( 9u * ( m->nres - 1u ) + 7u );
	uint8_t room = (uint8_t)( GFX_H - y0 );
	uint8_t ry = y0;
	if ( block <= room )
		ry = (uint8_t)( y0 + ( room - block ) / 2u );
	for ( uint8_t k = 0; k < m->nres; k++, ry = (uint8_t)( ry + 9u ) )
		gfx_text( g, centre_ink( m->res[k] ), ry, m->res[k], true );
}

// Readback. "Show on home" is absent when the charger gives no V and no I.
// Check stays. The sentence is 5x7, under the heading.
static void draw_readback( gfx_t *g, const model_t *m )
{
	heading( g, "Readback" );
	uint8_t checkY;
	bool checkFocus;
	if ( m->nomeas )
	{
		const char *t = "No V/I measurement";
		gfx_text( g, centre_ink( t ), 12, t, true );
		// Row 1, not row 2: three result lines then stay on the screen.
		checkY = list_y( 1 );
		checkFocus = true;
	}
	else
	{
		row_pair( g, list_y( 0 ), "Show on home", m->show ? "on" : "off", m->focus == 0, false, GFX_W );
		checkY = list_y( 1 );
		checkFocus = m->focus == 1;
	}
	row_text( g, checkY, "Check", checkFocus, GFX_W );
	draw_results( g, m, (uint8_t)( checkY + LIST_RH + 2u ) );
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
	gfx_text( g, centre_ink( m->line ), MENU_Y, m->line, true );
	if ( m->setBar )
	{
		gfx_fill( g, SETVI_BAR_X, SETVI_BAR_Y, SETVI_BAR_W, 1, true );
		gfx_fill( g, SETVI_BAR_X, (uint8_t)( SETVI_BAR_Y + SETVI_BAR_H - 1u ), SETVI_BAR_W, 1, true );
		gfx_fill( g, SETVI_BAR_X, SETVI_BAR_Y, 1, SETVI_BAR_H, true );
		gfx_fill( g, (uint8_t)( SETVI_BAR_X + SETVI_BAR_W - 1u ), SETVI_BAR_Y, 1, SETVI_BAR_H, true );
		if ( m->setBar > 1u )
			gfx_fill( g, (uint8_t)( SETVI_BAR_X + 1u ), (uint8_t)( SETVI_BAR_Y + 1u ),
				(uint8_t)( m->setBar - 1u ), (uint8_t)( SETVI_BAR_H - 2u ), true );
	}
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
	uint8_t vis = 0;
	for ( uint8_t i = 0; i < LIST_N && m->first + i < LIM_ROWS; i++ )
	{
		uint8_t k = (uint8_t)( m->first + i );
		bool focus = k == m->focus;
		row_pair( g, list_y( i ), lab[k], val[k], focus, focus && m->edit, THUMB_X );
		vis++;
	}
	draw_thumb( g, LIM_ROWS, m->first, vis );
}

// The note's only choice. "ok" is dark text in a white box. A press closes
// the note. A later note with two choices uses the same box on the focus.
static void draw_ok( gfx_t *g )
{
	const char *ok = "ok";
	uint8_t bw = (uint8_t)( gfx_text_w( ok ) - 1u + 10u );
	uint8_t x = (uint8_t)( ( GFX_W - bw ) / 2u );
	gfx_fill_round( g, x, 46, bw, 14 );
	gfx_text( g, (uint8_t)( x + 5u ), 49, ok, false );
}

static void draw_scan( gfx_t *g, const model_t *m )
{
	heading( g, "Scan charger" );
	if ( m->pop == 1u )
	{
		char v[VIEW_MAX + 1], a[VIEW_MAX + 1], line[22];
		const char *title = "PD profile was set to";
		view_volts( m->popMv, v );
		view_amps( m->popMa, a );
		unsigned n = 0;
		for ( const char *s = v; *s && n + 1u < sizeof line; s++ )
			line[n++] = *s;
		if ( n + 4u < sizeof line )
		{
			line[n++] = ' ';
			line[n++] = '/';
			line[n++] = ' ';
		}
		for ( const char *s = a; *s && n + 1u < sizeof line; s++ )
			line[n++] = *s;
		line[n] = 0;
		gfx_text( g, centre_ink( title ), 14, title, true );
		gfx_text( g, centre_ink( line ), 26, line, true );
		draw_ok( g );
		return;
	}
	if ( m->pop )
	{
		const char *t = s_preText[m->pop];
		gfx_text( g, centre_ink( t ), 22, t, true );
		draw_ok( g );
		return;
	}
	if ( m->msg )
	{
		// One status line, centred below the heading (y 10-63).
		const char *t = s_msgText[m->msg];
		gfx_text( g, centre_ink( t ), 10 + ( GFX_H - 10 - 8 ) / 2, t, true );
		return;
	}
	char t[VIEW_MAX + 1];
	uint8_t maxX = m->nrow > LIST_N ? THUMB_X : GFX_W;
	uint8_t vis = 0;
	for ( uint8_t i = 0; i < LIST_N && m->first + i < m->nrow; i++ )
	{
		view_pdo( m->pdo[m->first + i], t );
		row_text( g, list_y( i ), t, m->first + i == m->focus, maxX );
		vis++;
	}
	draw_thumb( g, m->nrow, m->first, vis );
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

// ------------------------------------------------------------ splash

// round(steps * clamp(num / den, 0, 1)). Half goes up. den is even.
static int splash_n( int num, int den, int steps )
{
	if ( num <= 0 )
		return 0;
	if ( num >= den )
		return steps;
	return ( steps * num + den / 2 ) / den;
}

// Draw time of the badge. While a stroke moves, the time steps by FRAME_MS.
// From BADGE_DONE_MS the badge is complete and the time stays.
static uint16_t badge_mark( uint32_t elapsed )
{
	if ( elapsed >= BADGE_DONE_MS )
		return BADGE_DONE_MS;
	return (uint16_t)( elapsed / FRAME_MS * FRAME_MS );
}

// Rounded outline. The order is the splash reference: top edge, top-right
// corner, right edge, bottom-right corner, bottom edge, bottom-left
// corner, left edge, top-left corner. n is the count of points to draw.
static void splash_outline( gfx_t *g, int x, int y, int w, int h, int n )
{
	if ( n <= 0 )
		return;
	int x1 = x + w - 1;
	int y1 = y + h - 1;
	for ( int i = x + 2; i <= x1 - 2; i++ )
	{
		gfx_pixel( g, i, y, true );
		if ( --n == 0 )
			return;
	}
	gfx_pixel( g, x1 - 1, y + 1, true );
	if ( --n == 0 )
		return;
	for ( int i = y + 2; i <= y1 - 2; i++ )
	{
		gfx_pixel( g, x1, i, true );
		if ( --n == 0 )
			return;
	}
	gfx_pixel( g, x1 - 1, y1 - 1, true );
	if ( --n == 0 )
		return;
	for ( int i = x1 - 2; i >= x + 2; i-- )
	{
		gfx_pixel( g, i, y1, true );
		if ( --n == 0 )
			return;
	}
	gfx_pixel( g, x + 1, y1 - 1, true );
	if ( --n == 0 )
		return;
	for ( int i = y1 - 2; i >= y + 2; i-- )
	{
		gfx_pixel( g, x, i, true );
		if ( --n == 0 )
			return;
	}
	gfx_pixel( g, x + 1, y + 1, true );
}

// One circle, dx then dy. The first point is the top. The order is clockwise.
// Radius 6: 72 points. Radius 2: 28 points. Same points as the splash reference.
static const int8_t s_ring6[] = {
	0, -6, 1, -6, 1, -6, 2, -6, 2, -6, 3, -5, 3, -5, 3, -5, 4, -5, 4, -4, 5, -4, 5, -3,
	5, -3, 5, -3, 6, -2, 6, -2, 6, -1, 6, -1, 6, 0, 6, 1, 6, 1, 6, 2, 6, 2, 5, 3, 5, 3,
	5, 3, 5, 4, 4, 4, 4, 5, 3, 5, 3, 5, 3, 5, 2, 6, 2, 6, 1, 6, 1, 6, 0, 6, -1, 6, -1, 6,
	-2, 6, -2, 6, -3, 5, -3, 5, -3, 5, -4, 5, -4, 4, -5, 4, -5, 3, -5, 3, -5, 3, -6, 2, -6, 2,
	-6, 1, -6, 1, -6, 0, -6, -1, -6, -1, -6, -2, -6, -2, -5, -3, -5, -3, -5, -3, -5, -4, -4, -4,
	-4, -5, -3, -5, -3, -5, -3, -5, -2, -6, -2, -6, -1, -6, -1, -6
};
static const int8_t s_ring2[] = {
	0, -2, 0, -2, 1, -2, 1, -2, 2, -1, 2, -1, 2, 0, 2, 0, 2, 0, 2, 1, 2, 1, 1, 2, 1, 2,
	0, 2, 0, 2, 0, 2, -1, 2, -1, 2, -2, 1, -2, 1, -2, 0, -2, 0, -2, 0, -2, -1, -2, -1, -1, -2,
	-1, -2, 0, -2
};

_Static_assert( sizeof s_ring6 == RING6_N * 2, "jack circle" );
_Static_assert( sizeof s_ring2 == RING2_N * 2, "hole circle" );
_Static_assert( OUTLINE_N( 108, 52 ) == 308, "badge outline" );
_Static_assert( BADGE_DONE_MS == 1520, "badge complete time" );

static void splash_ring( gfx_t *g, int cx, int cy, const int8_t *pts, int n )
{
	for ( int i = 0; i < n; i++ )
		gfx_pixel( g, cx + pts[2 * i], cy + pts[2 * i + 1], true );
}

// BenchPD at 2x, y 34, centred. shown is the width from the left, in pixels.
static void splash_name( gfx_t *g, int shown )
{
	const char *name = "BenchPD";
	uint8_t w = gfx_text2_w( name );
	uint8_t x = (uint8_t)( ( GFX_W - w ) / 2u );
	if ( shown <= 0 )
		return;
	if ( shown > (int)w )
		shown = (int)w;
	gfx_text2( g, x, 34, name, true );
	if ( shown < (int)w )
		gfx_fill( g, (uint8_t)( x + shown ), 34, (uint8_t)( w - shown ), 16, false );
}

static void splash_centre( gfx_t *g, const char *s, uint8_t y )
{
	uint8_t w = gfx_text2_w( s );
	gfx_text2( g, (uint8_t)( ( GFX_W - w ) / 2u ), y, s, true );
}

// The badge at draw time t (ms from panel_init).
static void draw_badge( gfx_t *g, uint16_t t )
{
	splash_outline( g, 10, 6, 108, 52, splash_n( (int)t, OUT_MS, OUTLINE_N( 108, 52 ) ) );
	splash_ring( g, 52, 20, s_ring6, splash_n( (int)t - JACK1_AT, JACK_LEN_MS, RING6_N ) );
	splash_ring( g, 76, 20, s_ring6, splash_n( (int)t - JACK2_AT, JACK_LEN_MS, RING6_N ) );
	splash_ring( g, 52, 20, s_ring2, splash_n( (int)t - HOLE1_AT, HOLE_LEN_MS, RING2_N ) );
	splash_ring( g, 76, 20, s_ring2, splash_n( (int)t - HOLE2_AT, HOLE_LEN_MS, RING2_N ) );
	splash_name( g, splash_n( (int)t - NAME_AT, NAME_LEN_MS, gfx_text2_w( "BenchPD" ) ) );
}

// Developer at y 12 and Mode at y 36, both at 2x and centred.
static void draw_dev( gfx_t *g )
{
	splash_centre( g, "Developer", 12 );
	splash_centre( g, "Mode", 36 );
}

// The model of the screen now.
static void build( model_t *m, uint32_t now )
{
	memset( m, 0, sizeof( *m ) ); // padding too: models compare with memcmp()
	if ( !s_home )
	{
		uint32_t e = (uint32_t)( now - s_t0 );
		if ( e < PANEL_SPLASH_MS )
		{
			m->phase = PHASE_BADGE;
			m->mark = badge_mark( e );
		}
		else
			m->phase = PHASE_DEV;
		return;
	}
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
		m->nomeas = rb_no_vi();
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
		m->pop = s_pop;
		m->popMv = s_popMv;
		m->popMa = s_popMa;
		for ( uint8_t k = 0; k < m->nrow; k++ )
			m->pdo[k] = pe->pdo[k];
		return;
	}
	if ( s_screen == SCR_LIMITS )
	{
		lim_scroll();
		m->focus = s_focus;
		m->first = s_lFirst;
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
		if ( setvi_sends() && !keys_any_down() )
		{
			uint32_t e = (uint32_t)( now - s_saveMs );
			if ( e > PANEL_SAVE_MS )
				e = PANEL_SAVE_MS;
			// One pixel per step. The model changes only when the width changes,
			// so the screen is not drawn on every pass.
			uint32_t px = ( e * ( SETVI_BAR_W - 2u ) ) / PANEL_SAVE_MS;
			m->setBar = (uint8_t)( 1u + px );
		}
		return;
	}
	m->cursor = s_cursor;
	m->full = s_rowHidden;
	m->tag = limit_tag();
	// Measured digits: "Show on home" on and a fresh voltage or current.
	// The missing field stays the set point copied above.
	uint32_t mmv;
	uint16_t mma;
	bool vOk, iOk, cl;
	if ( ctl_readback_show() && ctl_readback_meas( now, &mmv, &vOk, &mma, &iOk, &cl ) )
	{
		if ( vOk )
			m->mv = mmv > 65535u ? 65535u : (uint16_t)mmv; // the display text stops at 65.53 V
		if ( iOk )
			m->ma = mma;
		m->mtag = cl ? 2u : 1u;
	}
	view_range( &r, m->r1, m->r2 );
	view_contract( pe, s_lastResult, m->st, m->cv, m->ci );
	// Large digits: measured output. The right-hand voltage and current
	// stay the set point, with no extra words. The letter on the current
	// digit is A, from view_amps().
	if ( !s_out )
	{
		s_win = false;
		s_have = false;
		s_avgUv = 0;
		s_avgUa = 0;
		s_avgN = 0;
	}
	else if ( s_avgN != 0u && !s_win )
	{
		s_avgT0 = now;
		s_win = true;
	}
	else if ( s_win && s_avgN != 0u && (uint32_t)( now - s_avgT0 ) >= PANEL_METER_MS )
	{
		s_showUv = s_avgUv;
		s_showUa = s_avgUa;
		s_avgUv = 0;
		s_avgUa = 0;
		s_avgN = 0;
		s_win = false;
		s_have = true;
	}
	if ( s_have )
	{
		uint32_t mv = s_showUv / 1000u;
		int32_t ua = s_showUa < 0 ? 0 : s_showUa;
		uint32_t ma = (uint32_t)ua / 1000u;
		if ( mv > 65535u )
			mv = 65535u;
		if ( ma > 65535u )
			ma = 65535u;
		m->mv = (uint16_t)mv;
		m->ma = (uint16_t)ma;
		view_volts( s_mv, m->cv );
		view_amps( s_ma, m->ci );
		m->mtag = 0;
	}
}

// ------------------------------------------------------------ API

void panel_meter( bool on, uint32_t seq, uint32_t vbus_uV, int32_t current_uA )
{
	s_out = on;
	if ( !on )
	{
		s_outSeq = 0;
		return;
	}
	if ( seq == 0u || seq == s_outSeq )
		return;
	s_outSeq = seq;
	if ( s_avgN == 65535u )
		return;
	s_avgN++;
	if ( s_avgN == 1u )
	{
		s_avgUv = vbus_uV;
		s_avgUa = current_uA;
		return;
	}
	if ( vbus_uV >= s_avgUv )
		s_avgUv += ( vbus_uV - s_avgUv ) / s_avgN;
	else
		s_avgUv -= ( s_avgUv - vbus_uV ) / s_avgN;
	s_avgUa += ( current_uA - s_avgUa ) / (int32_t)s_avgN;
}

void panel_init( uint32_t now, bool knobHeld )
{
	gfx_init( &s_front );
	s_drawnValid = false;
	s_out = false;
	s_outSeq = 0;
	s_avgUv = 0;
	s_avgUa = 0;
	s_avgN = 0;
	s_win = false;
	s_have = false;
	s_screen = SCR_SPLASH;
	s_t0 = now;
	s_knob = knobHeld;
	s_home = false;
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
	s_lFirst = 0;
	s_pFirst = 0;
	s_rowPend = false;
	s_pop = 0;
	s_preMsg = 0;
	s_usePending = false;
	s_rbAsk = false;
	s_rbAbsent = false;
	s_rbTimeouts = 0;
	s_rbPrev = ctl_readback_result();
	s_rbEndMs = now - RB_POLL_MS;
	s_rbCaps = ctl_pe()->c.capsRx;
	s_rbUser = ctl_readback_user_count();
	s_rbNoVi = false;
	s_actMs = now;
	s_dim = false;
	s_rowMs = now; // home_enter() starts the 5 s when home appears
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
	if ( !s_home && (uint32_t)( now - s_t0 ) >= splash_ms() )
		home_enter( now );
	// Save timer (D33): it restarts when the switch goes up and never ends
	// while the switch is down. During the splash the timers do not run.
	bool down = keys_any_down();
	if ( s_home )
	{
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
	}
	s_wasDown = down;

	clear_result();
	commit();
	use_step( now );
	if ( s_preMsg && (uint32_t)( now - s_preMsgMs ) >= PRE_TEXT_MS )
		s_preMsg = 0;
	if ( s_screen == SCR_SCAN )
	{
		scan_row_step();
		scan_step( now );
	}
	rb_step( now );
	follow_target();

	model_t m;
	build( &m, now );
	if ( s_drawnValid && memcmp( &m, &s_drawn, sizeof( m ) ) == 0 )
		return; // no change: no drawing
	gfx_clear( &s_back ); // 4 bytes at a time
	if ( m.phase == PHASE_BADGE )
		draw_badge( &s_back, m.mark );
	else if ( m.phase == PHASE_DEV )
		draw_dev( &s_back );
	else if ( m.screen == SCR_SETVI )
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
