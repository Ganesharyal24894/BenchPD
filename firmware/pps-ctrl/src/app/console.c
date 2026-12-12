// Terminal console. See console.h.

#include <stdbool.h>
#include <stddef.h>

#include "app/cmd.h"
#include "app/console.h"
#include "lib/out.h"
#include "pd/pd_phy.h"
#include "pd/pps_limits.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0"
#endif

static pe_t *s_pe;
static uint32_t s_resetFlags;
static char s_line[CONSOLE_LINE_MAX + 1];
static int s_len;
static bool s_ready;
static bool s_tooLong;

void console_init( pe_t *pe, uint32_t resetFlags )
{
	s_pe = pe;
	s_resetFlags = resetFlags;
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

// Reset flags in RCC_RSTSCKR (RM section 3.4.8, plan.md F7). A USB PD reset
// sets the software reset flag (RM p.13).
static void print_reset_flags( uint32_t flags )
{
	static const struct
	{
		uint32_t mask;
		const char *name;
	} names[] = {
		{ 1u << 31, "LPWR" }, { 1u << 30, "WWDG" }, { 1u << 29, "IWDG" },
		{ 1u << 28, "SOFT" }, { 1u << 27, "POR" },  { 1u << 26, "PIN" },
	};
	out_printf( "0x%08x", (unsigned)flags );
	for ( size_t i = 0; i < sizeof( names ) / sizeof( names[0] ); i++ )
		if ( flags & names[i].mask )
		{
			out_puts( " " );
			out_puts( names[i].name );
		}
}

static void print_contract( const pd_contract_t *c )
{
	if ( c->kind == CT_NONE )
	{
		out_puts( "none" );
		return;
	}
	out_printf( "%s PDO%u ", c->kind == CT_PPS ? "PPS" : "FIXED", (unsigned)c->pos );
	out_milli( c->mv, "V " );
	out_milli( c->ma, "A" );
}

void console_print_caps( void )
{
	const pe_t *pe = s_pe;
	if ( pe->npdo == 0 )
	{
		out_puts( "CAPS none (no Source_Capabilities since the last reset)\r\n" );
		return;
	}
	out_printf( "CAPS rev=%s pdos=%u header=0x%04x\r\n", pe->rev >= PD_REV_30 ? "3.0" : "2.0",
		(unsigned)pe->npdo, (unsigned)pe->capsHeader );
	for ( unsigned i = 0; i < pe->npdo && i < PD_MAX_OBJ; i++ )
	{
		pd_pdo_info_t info;
		pd_pdo_decode( pe->pdo[i], &info );
		out_printf( "PDO %u ", i + 1u );
		switch ( info.kind )
		{
		case PDO_KIND_FIXED:
			out_puts( "FIXED " );
			out_milli( info.maxMv, "V " );
			out_milli( info.maxMa, "A" );
			break;
		case PDO_KIND_BATTERY:
			out_puts( "BATTERY " );
			out_milli( info.minMv, "-" );
			out_milli( info.maxMv, "V" );
			break;
		case PDO_KIND_VARIABLE:
			out_puts( "VARIABLE " );
			out_milli( info.minMv, "-" );
			out_milli( info.maxMv, "V " );
			out_milli( info.maxMa, "A" );
			break;
		case PDO_KIND_PPS:
			out_puts( "PPS " );
			out_milli( info.minMv, "-" );
			out_milli( info.maxMv, "V " );
			out_milli( info.maxMa, "A (set range " );
			out_milli( pd_pps_low_mv( info.minMv ), "-" );
			out_milli( info.maxMv, "V, " );
			out_milli( PPS_MIN_MA, "-" );
			out_milli( info.maxMa, "A)" );
			break;
		default:
			out_puts( "APDO (not PPS, not used)" );
			break;
		}
		out_printf( " raw=0x%08x\r\n", (unsigned)pe->pdo[i] );
	}
}

void console_print_status( void )
{
	const pe_t *pe = s_pe;
	const pe_counts_t *c = &pe->c;
	phy_stats_t ps;
	phy_get_stats( &ps );

	out_printf( "STATUS fw=%s state=%s uptime_ms=%u\r\n", FW_VERSION, pe_state_name( pe->state ),
		(unsigned)phy_now_ms() );
	out_puts( "RESET " );
	print_reset_flags( s_resetFlags );
	out_puts( "\r\n" );
	static const char *const rpNames[] = { "none", "default", "1.5A", "3.0A" };
	out_printf( "CC line=CC%u rp_at_attach=%s\r\n", (unsigned)ps.ccLine, rpNames[ps.rpClass & 3u] );
	console_print_caps();
	out_puts( "CONTRACT " );
	print_contract( &pe->active );
	out_puts( "\r\nSETPOINT " );
	if ( pe->target.kind == CT_PPS )
		print_contract( &pe->target );
	else
		out_puts( "FIXED 5V" );
	out_printf( "%s\r\n", pe->targetPending ? " (pending)" : "" );
	out_printf( "COUNT accept=%u reject=%u wait=%u ps_rdy=%u requests=%u keepalive=%u\r\n",
		(unsigned)c->accept, (unsigned)c->reject, (unsigned)c->wait, (unsigned)c->psRdy, (unsigned)c->requests,
		(unsigned)c->keepAlive );
	out_printf( "COUNT hard_reset_rx=%u hard_reset_tx=%u soft_reset_rx=%u soft_reset_tx=%u\r\n",
		(unsigned)c->hardResetRx, (unsigned)c->hardResetTx, (unsigned)c->softResetRx,
		(unsigned)c->softResetTx );
	out_printf( "COUNT caps_rx=%u tx_fail=%u not_supported=%u sink_cap=%u protocol_err=%u\r\n",
		(unsigned)c->capsRx, (unsigned)c->txFail, (unsigned)c->notSupported, (unsigned)c->sinkCapTx,
		(unsigned)c->protocolErr );
	out_printf( "COUNT sink_tx_ng=%u sink_tx_forced=%u rx=%u rx_dup=%u crc_err=%u len_err=%u\r\n",
		(unsigned)c->sinkTxNg, (unsigned)c->sinkTxForced, (unsigned)ps.rxMsgs, (unsigned)ps.rxDups,
		(unsigned)ps.crcErrs, (unsigned)ps.lenErrs );
	out_printf( "COUNT overrun=%u tx_timeout=%u buf_err=%u out_dropped=%u\r\n", (unsigned)ps.overruns,
		(unsigned)ps.txTimeouts, (unsigned)ps.bufErrs, (unsigned)out_dropped() );
	out_puts( "NOTE Hard Reset counts start at 0 after each restart (VBUS goes to 0 V).\r\n" );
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
	// Round to the PPS steps (PD32 Table 6.21: 20 mV, 50 mA), then check.
	uint32_t mv = pd_round_step( mvIn, PPS_STEP_MV );
	uint32_t ma = pd_round_step( maIn, PPS_STEP_MA );
	pd_sel_t sel;
	int r = pe_request_pps( s_pe, (uint16_t)mv, (uint16_t)ma, &sel );
	switch ( r )
	{
	case PE_REQ_OK:
		out_puts( "OK request PPS APDO" );
		out_printf( "%u ", (unsigned)sel.pos );
		out_milli( mv, "V " );
		out_milli( ma, "A\r\n" );
		break;
	case PE_REQ_REFUSED: print_refusal( &sel, mv, ma ); break;
	case PE_REQ_NO_CAPS: out_puts( "REFUSED: no Source_Capabilities yet. No Request sent.\r\n" ); break;
	case PE_REQ_BUSY: out_puts( "REFUSED: negotiation in progress, try again. No Request sent.\r\n" ); break;
	case PE_REQ_REV20: out_puts( "REFUSED: the source uses PD 2.0, no PPS. No Request sent.\r\n" ); break;
	default: out_puts( "REFUSED. No Request sent.\r\n" ); break;
	}
}

static void exec_5v( void )
{
	int r = pe_request_5v( s_pe );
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
	case CMD_STATUS: console_print_status(); break;
	case CMD_CAPS: console_print_caps(); break;
	case CMD_HELP: print_help(); break;
	default: out_printf( "ERROR %s\r\n", c.err ? c.err : "bad command" ); break;
	}
}
