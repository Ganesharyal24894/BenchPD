/*
 * pps-ctrl: USB PD PPS sink with a debug terminal, for the WeAct
 * CH32X035F8U6 board.
 *
 * Contract: notes/pps-control/requirements.md.
 * Design notes and open points: notes/pps-control/impl-notes.md.
 * Based on ch32fun examples_x035/usbpd_sink (2025-06-21 Bogdan Ionescu,
 * MIT licence, see ../ch32fun/LICENSE), on firmware/pd-detect and on the
 * WCH EVT USBPD_SNK example.
 *
 * Behaviour:
 * 1. At attach, request the fixed 5 V PDO 1. Never a fixed PDO above 5 V.
 * 2. Commands from the SDI terminal (minichlink -T): set, 5v, status, caps,
 *    help.
 * 3. In PPS mode, send the same PPS Request each 5 s (keep-alive).
 *
 * Main loop rules:
 * - No step waits for the debugger. sdi_poll() returns at once when no
 *   host reads the link.
 * - Text is printed into a RAM ring only, never in the PD interrupt and
 *   never before a time-critical send.
 * - No sleep or WFI: the debug module must stay available.
 */
#include "ch32fun.h"

#include "app/console.h"
#include "app/ctl.h"
#include "lib/out.h"
#include "pd/pd_phy.h"
#include "pd/pd_policy.h"
#include "board/sdi.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0"
#endif
#ifndef BUILD_DATE
#define BUILD_DATE "unknown"
#endif

static pe_t s_pe;

int main( void )
{
	SystemInit();

	// Reset flags of this boot (RM section 3.4.8, plan.md F7). Keep them,
	// then clear them for the next boot (RMVF, as in pd-detect main.c).
	uint32_t resetFlags = RCC->RSTSCKR;
	RCC->RSTSCKR |= RCC_RMVF;

	sdi_init();
	out_init();
	phy_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, resetFlags );
	console_init();

	out_printf( "pps-ctrl %s build %s\r\n", FW_VERSION, BUILD_DATE );
	if ( PPS_V_FLOOR_MV > 0u )
		out_printf( "PPS voltage floor %u mV\r\n", (unsigned)PPS_V_FLOOR_MV );
	out_puts( "Type help for the commands.\r\n" );

	while ( 1 )
	{
		uint32_t now = phy_now_ms();
		pe_step( &s_pe, now ); // PD first
		sdi_poll();
		console_poll();
	}
}
