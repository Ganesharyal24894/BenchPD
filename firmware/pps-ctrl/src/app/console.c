// Terminal console. See console.h.

#include <stdbool.h>

#include "app/cmd.h"
#include "app/console.h"
#include "app/ctl.h"
#include "app/report.h"
#include "app/settings.h"
#include "app/view.h"
#include "lib/out.h"
#include "pd/pd_phy.h"
#include "pd/pps_limits.h"

static char s_line[CONSOLE_LINE_MAX + 1];
static int s_len;
static bool s_ready;
static bool s_tooLong;
static bool s_rbWait; // a shell readback check is open: print its CHECK line

void console_init( void )
{
	s_len = 0;
	s_ready = false;
	s_tooLong = false;
	s_rbWait = false;
}

void console_rx_byte( uint8_t ch )
{
	if ( s_ready )
		return; // one line at a time; the main loop runs it soon
	if ( ch == '\r' || ch == '\n' )
	{
		if ( s_tooLong )
		{
			out_puts( "ERROR line too long\r\n" );
			s_tooLong = false;
			s_len = 0;
			return;
		}
		if ( s_len > 0 )
		{
			s_line[s_len] = 0;
			s_ready = true;
		}
		return;
	}
	if ( ch == 8u || ch == 127u ) // backspace, delete
	{
		if ( s_len > 0 )
			s_len--;
		return;
	}
	if ( ch < 32u || ch > 126u )
		return;
	if ( s_len >= CONSOLE_LINE_MAX )
	{
		s_tooLong = true;
		return;
	}
	s_line[s_len++] = (char)ch;
}

static void print_check( void );

void console_poll( void )
{
	if ( s_rbWait && ctl_readback_result() != CTL_RB_CHECKING )
	{
		s_rbWait = false;
		print_check();
	}
	if ( !s_ready )
		return;
	console_exec( s_line );
	s_len = 0;
	s_ready = false;
}

static void print_help( void )
{
	out_puts( "Commands:\r\n"
			  "  set <V> <A>  PPS voltage and current limit, for example set 9.00 1.50\r\n"
			  "  5v           back to fixed 5 V (PDO 1)\r\n"
			  "  status       PDOs, contract, set point, counts, reset reason\r\n"
			  "  caps         PDO list\r\n"
			  "  limit [on|off]  user limits; limit <minV> <maxV> <maxA> sets them\r\n"
			  "  preset [use|save <n>]  presets 1-10; use requests, save stores the set point\r\n"
			  "  readback [on|off|check]  PPS_Status readback\r\n" );
}

// "4.00V-11.00V max 2.00A" or "no PPS".
static void print_range( const pps_range_t *r )
{
	if ( !r->any )
	{
		out_puts( "no PPS" );
		return;
	}
	out_milli( r->minMv, "V-" );
	out_milli( r->maxMv, "V max " );
	out_milli( r->maxMa, "A" );
}

static void eff_range( pps_range_t *r )
{
	const pe_t *pe = ctl_pe();
	pd_pps_eff_range( pe->pdo, pe->npdo, ctl_user_limits(), r );
}

static void print_refusal( const pd_sel_t *sel, uint32_t mv, uint32_t ma )
{
	out_puts( "REFUSED " );
	out_milli( mv, "V " );
	out_milli( ma, "A: " );
	switch ( sel->result )
	{
	case SEL_NO_PPS: out_puts( "the charger offers no PPS APDO" ); break;
	case SEL_I_LOW: out_milli( PPS_MIN_MA, "A is the lowest current limit" ); break;
	case SEL_V_RANGE: out_puts( "no PPS APDO covers this voltage (see caps)" ); break;
	case SEL_I_HIGH:
		out_puts( "current above the APDO maximum of " );
		out_milli( sel->limit, "A at this voltage" );
		break;
	case SEL_LIMIT:
	{
		pps_range_t r;
		eff_range( &r );
		if ( !r.any )
		{
			out_puts( "outside the user limits (no PPS range left, see limit)" );
			break;
		}
		out_puts( "outside the user limits " );
		print_range( &r );
		out_puts( " (see limit)" );
		break;
	}
	default: out_puts( "set point not valid" ); break;
	}
	out_puts( ". No Request sent.\r\n" );
}

// "REFUSED: <reason>" for a PE_REQ_* result that is not a selection,
// then tail. One place for the texts of set, 5v, preset use and readback.
static const char *const s_noReq = ". No Request sent.\r\n";
static void refuse( int r, const char *tail )
{
	const char *why;
	switch ( r )
	{
	case PE_REQ_NO_CAPS: why = "no Source_Capabilities yet"; break;
	case PE_REQ_BUSY: why = "negotiation in progress, try again"; break;
	case PE_REQ_REV20: why = "the source uses PD 2.0, no PPS"; break;
	case PE_REQ_NOT_PPS: why = "no PPS contract"; break;
	default: why = "PDO 1 is not fixed 5 V"; break;
	}
	out_puts( "REFUSED: " );
	out_puts( why );
	out_puts( tail );
}

// The reply to a PPS request (set, preset use).
static void reply_set( const ctl_set_t *rp )
{
	ctl_set_t r = *rp;
	switch ( r.result )
	{
	case PE_REQ_OK:
		out_puts( "OK request PPS APDO" );
		out_printf( "%u ", (unsigned)r.sel.pos );
		out_milli( r.mv, "V " );
		out_milli( r.ma, "A\r\n" );
		break;
	case PE_REQ_REFUSED: print_refusal( &r.sel, r.mv, r.ma ); break;
	case PE_REQ_SAME:
		out_printf( "OK already PPS APDO%u ", (unsigned)ctl_pe()->active.pos );
		out_milli( r.mv, "V " );
		out_milli( r.ma, "A. No Request sent.\r\n" );
		break;
	case PE_REQ_NO_CAPS:
	case PE_REQ_BUSY:
	case PE_REQ_REV20: refuse( r.result, s_noReq ); break;
	default: out_puts( "REFUSED. No Request sent.\r\n" ); break;
	}
}

static void exec_set( uint32_t mvIn, uint32_t maIn )
{
	ctl_set_t r;
	ctl_set_pps( mvIn, maIn, &r );
	reply_set( &r );
}

// ------------------------------------------------------------ preset (D59)

static void exec_preset( const cmd_t *c )
{
	if ( c->form == PRE_LIST )
	{
		for ( uint8_t k = 0; k < PRESET_N; k++ )
		{
			const preset_t *p = ctl_preset( k );
			out_printf( "PRESET %u ", (unsigned)( k + 1u ) );
			if ( p->mv == 0 )
			{
				out_puts( "--\r\n" );
				continue;
			}
			out_milli( p->mv, "V " );
			out_milli( p->ma, ctl_preset_na( k ) ? "A n/a\r\n" : "A\r\n" );
		}
		out_printf( "(flash: %s)\r\n", settings_state_name() );
		return;
	}
	uint8_t k = (uint8_t)( c->slot - 1 );
	if ( c->form == PRE_USE )
	{
		ctl_set_t r;
		if ( ctl_preset_use( k, &r ) == CTL_PRESET_EMPTY )
			out_printf( "REFUSED preset %d is empty. No Request sent.\r\n", c->slot );
		else
			reply_set( &r );
		return;
	}
	bool pps = ctl_preset_save( k );
	const preset_t *p = ctl_preset( k );
	out_printf( "OK preset %d = ", c->slot );
	out_milli( p->mv, "V " );
	out_milli( p->ma, pps ? "A (the set point now)\r\n" : "A (fixed 5 V: the start value)\r\n" );
}

// ------------------------------------------------------------ readback (D59)

// "CHECK ..." line of the last result (D55 texts).
static void print_check( void )
{
	const pe_t *pe = ctl_pe();
	int res = ctl_readback_result();
	if ( res != CTL_RB_DATA )
	{
		char l[3][VIEW_MAX + 1]; // the panel text (view_check())
		view_check( res, &pe->ppsSt, false, l );
		out_printf( "CHECK %s\r\n", l[0] );
		return;
	}
	out_printf( "CHECK V=%s I=%s CL=%s\r\n", pe->ppsSt.vRaw != PPS_ST_V_NONE ? "yes" : "no",
		pe->ppsSt.iRaw != PPS_ST_I_NONE ? "yes" : "no", pe->ppsStClSeen ? "yes" : "flag only (not confirmed)" );
}

static void exec_readback( const cmd_t *c )
{
	if ( c->form == RBF_QUERY )
	{
		out_printf( "READBACK show=%s\r\n", ctl_readback_show() ? "on" : "off" );
		print_check();
		uint32_t mv;
		uint16_t ma;
		bool cl;
		if ( ctl_readback_fresh( phy_now_ms(), &mv, &ma, &cl ) )
		{
			out_puts( "MEASURED " );
			out_milli( mv, "V " );
			out_milli( ma, cl ? "A CL\r\n" : "A CV\r\n" );
		}
		return;
	}
	if ( c->form == RBF_OFF )
	{
		ctl_set_readback_show( false );
		out_puts( "OK readback off\r\n" );
		return;
	}
	if ( c->form == RBF_ON )
		ctl_set_readback_show( true );
	ctl_readback_user(); // a user check: the home poll may start again (D56)
	int r = ctl_readback_check();
	if ( c->form == RBF_ON )
		out_puts( r != PE_REQ_OK ? "OK readback on\r\n" : "OK readback on. Check started.\r\n" );
	else if ( r == PE_REQ_OK )
		out_puts( "OK check started\r\n" );
	if ( r != PE_REQ_OK )
		refuse( r, "\r\n" );
	else
		s_rbWait = true;
}

static void exec_5v( void )
{
	int r = ctl_set_5v();
	switch ( r )
	{
	case PE_REQ_OK: out_puts( "OK request fixed 5 V (PDO 1)\r\n" ); break;
	case PE_REQ_SAME: out_puts( "OK already fixed 5 V (PDO 1)\r\n" ); break;
	default: refuse( r, "\r\n" ); break;
	}
}

static void print_limits( const pps_user_t *u )
{
	out_puts( u->on ? "on " : "off " );
	out_milli( u->minMv, "V-" );
	out_milli( u->maxMv, "V max " );
	out_milli( u->maxMa, "A" );
}

static void exec_limit( const cmd_t *c )
{
	const pe_t *pe = ctl_pe();
	pps_user_t u = *ctl_user_limits();
	if ( c->form == LIM_QUERY )
	{
		out_puts( "LIMIT " );
		print_limits( &u );
		out_printf( " (flash: %s)\r\n", settings_state_name() );
		pps_range_t raw, r;
		pd_pps_range_raw( pe->pdo, pe->npdo, &raw );
		out_puts( "RANGE charger " );
		print_range( &raw );
		if ( raw.any )
		{
			eff_range( &r );
			out_puts( ", now " );
			print_range( &r );
		}
		out_puts( "\r\n" );
		return;
	}
	if ( c->form == LIM_ON || c->form == LIM_OFF )
		u.on = c->form == LIM_ON;
	else
	{
		// Rounding toward the inside (D35), then the bounds.
		uint32_t lo = ( c->minMv + PPS_STEP_MV - 1u ) / PPS_STEP_MV * PPS_STEP_MV;
		uint32_t hi = c->maxMv / PPS_STEP_MV * PPS_STEP_MV;
		uint32_t ma = c->maxMa / PPS_STEP_MA * PPS_STEP_MA;
		uint32_t v[2] = { lo, hi };
		for ( int i = 0; i < 2; i++ )
			if ( v[i] < LIM_V_LO || v[i] > LIM_V_HI )
			{
				out_puts( "REFUSED " );
				out_milli( v[i], "V: the limits go from " );
				out_milli( LIM_V_LO, "V to " );
				out_milli( LIM_V_HI, "V. Nothing changed.\r\n" );
				return;
			}
		if ( ma < LIM_I_LO )
		{
			out_puts( "REFUSED " );
			out_milli( ma, "A: " );
			out_milli( LIM_I_LO, "A is the lowest current limit. Nothing changed.\r\n" );
			return;
		}
		if ( ma > LIM_I_HI )
		{
			out_puts( "REFUSED " );
			out_milli( ma, "A: the limits go from " );
			out_milli( LIM_I_LO, "A to " );
			out_milli( LIM_I_HI, "A. Nothing changed.\r\n" );
			return;
		}
		if ( lo > hi )
		{
			out_puts( "REFUSED min V " );
			out_milli( lo, "V is above max V " );
			out_milli( hi, "V. Nothing changed.\r\n" );
			return;
		}
		u.minMv = (uint16_t)lo;
		u.maxMv = (uint16_t)hi;
		u.maxMa = (uint16_t)ma;
	}
	pd_contract_t before = pe->target;
	ctl_set_limits( &u );
	pps_range_t r;
	eff_range( &r );
	out_puts( "OK limit " );
	print_limits( &u );
	out_puts( ". Range now " );
	print_range( &r );
	out_puts( ".\r\n" );
	const pd_contract_t *t = &pe->target;
	if ( pe->targetPending && ( t->kind != before.kind || t->rdo != before.rdo ) )
	{
		if ( t->kind == CT_PPS )
		{
			out_puts( "OK set point cut to " );
			out_milli( t->mv, "V " );
			out_milli( t->ma, "A. Request pending.\r\n" );
		}
		else
			out_puts( "OK set point cut to fixed 5 V. Request pending.\r\n" );
	}
}

void console_exec( const char *line )
{
	cmd_t c;
	cmd_parse( line, &c );
	if ( c.kind == CMD_NONE )
		return;
	// The terminal does not show the typed text, so show it here.
	out_printf( "> %s\r\n", line );
	switch ( c.kind )
	{
	case CMD_SET: exec_set( c.mv, c.ma ); break;
	case CMD_5V: exec_5v(); break;
	case CMD_STATUS: report_status(); break;
	case CMD_CAPS: report_caps(); break;
	case CMD_HELP: print_help(); break;
	case CMD_LIMIT: exec_limit( &c ); break;
	case CMD_PRESET: exec_preset( &c ); break;
	case CMD_READBACK: exec_readback( &c ); break;
	default: out_printf( "ERROR %s\r\n", c.err ? c.err : "bad command" ); break;
	}
}
