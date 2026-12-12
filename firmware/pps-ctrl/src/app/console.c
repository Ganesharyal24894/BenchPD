// Terminal console. See console.h.

#include <stdbool.h>

#include "app/cmd.h"
#include "app/console.h"
#include "app/ctl.h"
#include "app/report.h"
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
			  "  caps         PDO list\r\n" );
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
	default: out_printf( "ERROR %s\r\n", c.err ? c.err : "bad command" ); break;
	}
}
