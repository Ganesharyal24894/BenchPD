// Caps and status text. See report.h.

#include <stddef.h>

#include "app/ctl.h"
#include "app/report.h"
#include "app/settings.h"
#include "lib/out.h"
#include "pd/pd_phy.h"
#include "pd/pps_limits.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0"
#endif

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

void report_caps( void )
{
	const pe_t *pe = ctl_pe();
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

void report_status( void )
{
	const pe_t *pe = ctl_pe();
	const pe_counts_t *c = &pe->c;
	phy_stats_t ps;
	phy_get_stats( &ps );

	out_printf( "STATUS fw=%s state=%s uptime_ms=%u\r\n", FW_VERSION, pe_state_name( pe->state ),
		(unsigned)phy_now_ms() );
	out_puts( "RESET " );
	print_reset_flags( ctl_reset_flags() );
	out_puts( "\r\n" );
	static const char *const rpNames[] = { "none", "default", "1.5A", "3.0A" };
	out_printf( "CC line=CC%u rp_at_attach=%s\r\n", (unsigned)ps.ccLine, rpNames[ps.rpClass & 3u] );
	report_caps();
	out_puts( "CONTRACT " );
	print_contract( &pe->active );
	out_puts( "\r\nSETPOINT " );
	if ( pe->target.kind == CT_PPS )
		print_contract( &pe->target );
	else
		out_puts( "FIXED 5V" );
	out_printf( "%s\r\n", pe->targetPending ? " (pending)" : "" );
	const pps_user_t *u = ctl_user_limits();
	out_printf( "LIMIT %s min_v=", u->on ? "on" : "off" );
	out_milli( u->minMv, " max_v=" );
	out_milli( u->maxMv, " max_a=" );
	out_milli( u->maxMa, "" );
	out_printf( " flash=%s\r\n", settings_state_name() );
	// Readback (D59): the support from the last PPS_Status of this boot.
	const char *v = "-", *i = "-", *cl = "-";
	if ( pe->ppsStHave )
	{
		v = pe->ppsSt.vRaw != PPS_ST_V_NONE ? "yes" : "no";
		i = pe->ppsSt.iRaw != PPS_ST_I_NONE ? "yes" : "no";
		cl = pe->ppsStClSeen ? "yes" : "unconfirmed";
	}
	out_printf( "READBACK show=%s v=%s i=%s cl=%s\r\n", ctl_readback_show() ? "on" : "off", v, i, cl );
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
	out_printf( "COUNT pps_status tx=%u rx=%u timeout=%u not_sup=%u late=%u\r\n", (unsigned)c->ppsStTx,
		(unsigned)c->ppsStRx, (unsigned)c->ppsStTimeout, (unsigned)c->ppsStNotSup, (unsigned)c->ppsStLate );
	out_puts( "NOTE Hard Reset counts start at 0 after each restart (VBUS goes to 0 V).\r\n" );
}
