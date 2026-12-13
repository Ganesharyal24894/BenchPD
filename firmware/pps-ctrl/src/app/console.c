// Terminal console. See console.h.

#include <stdbool.h>

#include "app/cmd.h"
#include "app/console.h"
#include "app/ctl.h"
#include "app/report.h"
#include "app/settings.h"
#include "lib/out.h"
#include "pd/pps_limits.h"

static char s_line[CONSOLE_LINE_MAX + 1];
static int s_len;
static bool s_ready;
static bool s_tooLong;

void console_init( void )
{
	s_len = 0;
	s_ready = false;
	s_tooLong = false;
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

void console_poll( void )
{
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
			  "  limit [on|off]  user limits; limit <minV> <maxV> <maxA> sets them\r\n" );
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
		out_puts( "outside the user limits " );
		print_range( &r );
		out_puts( " (see limit)" );
		break;
	}
	default: out_puts( "set point not valid" ); break;
	}
	out_puts( ". No Request sent.\r\n" );
}

static void exec_set( uint32_t mvIn, uint32_t maIn )
{
	ctl_set_t r;
	switch ( ctl_set_pps( mvIn, maIn, &r ) )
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
	case PE_REQ_NO_CAPS: out_puts( "REFUSED: no Source_Capabilities yet. No Request sent.\r\n" ); break;
	case PE_REQ_BUSY: out_puts( "REFUSED: negotiation in progress, try again. No Request sent.\r\n" ); break;
	case PE_REQ_REV20: out_puts( "REFUSED: the source uses PD 2.0, no PPS. No Request sent.\r\n" ); break;
	default: out_puts( "REFUSED. No Request sent.\r\n" ); break;
	}
}

static void exec_5v( void )
{
	int r = ctl_set_5v();
	switch ( r )
	{
	case PE_REQ_OK: out_puts( "OK request fixed 5 V (PDO 1)\r\n" ); break;
	case PE_REQ_SAME: out_puts( "OK already fixed 5 V (PDO 1)\r\n" ); break;
	case PE_REQ_NO_CAPS: out_puts( "REFUSED: no Source_Capabilities yet\r\n" ); break;
	case PE_REQ_BUSY: out_puts( "REFUSED: negotiation in progress, try again\r\n" ); break;
	default: out_puts( "REFUSED: PDO 1 is not fixed 5 V\r\n" ); break;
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
	default: out_printf( "ERROR %s\r\n", c.err ? c.err : "bad command" ); break;
	}
}
