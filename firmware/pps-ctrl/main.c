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
 * 2. Shell commands (set, 5v, status, caps, limit, help): on the UART of
 *    the debug header in normal mode, on the SDI terminal (minichlink -T)
 *    in service mode (PA0 held at reset).
 * 3. In PPS mode, send the same PPS Request each 5 s (keep-alive).
 * 4. Control panel: SSD1306 display (I2C, PB1/PB3) and two buttons
 *    (PA5, PA0); see notes/control-panel/plan.md.
 *
 * Main loop rules:
 * - No step waits for the debugger. sdi_poll() returns at once when no
 *   host reads the link.
 * - Text is printed into a RAM ring only, never in the PD interrupt and
 *   never before a time-critical send.
 * - No sleep or WFI: the debug module must stay available.
 * - Order in a pass (control panel D23): PD first, the terminal, keys and
 *   panel, then at most one display chunk last (the longest step).
 */
#include "ch32fun.h"

#include "app/console.h"
#include "app/ctl.h"
#include "app/keys.h"
#include "app/panel.h"
#include "app/settings.h"
#include "lib/out.h"
#include "pd/pd_phy.h"
#include "pd/pd_policy.h"
#include "board/board.h"
#include "board/buttons.h"
#include "board/display.h"
#include "board/flash.h"
#include "board/i2c_bb.h"
#include "board/sdi.h"
#include "board/uart.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0"
#endif
#ifndef BUILD_DATE
#define BUILD_DATE "unknown"
#endif

static pe_t s_pe;

// UART shell input (control panel D5): echo the typed text, then give the
// byte to the console. Printable bytes as they are, CR as CR LF,
// backspace and delete as "\b \b". The SDI terminal has no echo.
static void uart_rx( uint8_t ch )
{
	if ( ch >= 32u && ch <= 126u )
	{
		char s[2] = { (char)ch, 0 };
		out_puts( s );
	}
	else if ( ch == '\r' )
		out_puts( "\r\n" );
	else if ( ch == 8u || ch == 127u )
		out_puts( "\b \b" );
	console_rx_byte( ch );
}

int main( void )
{
	SystemInit();

	// Service mode (PA0 held at reset, control panel D10): SDI stays on and
	// the shell runs on the SDI terminal. Else the debug header is the UART
	// and the shell runs there (one console per boot, D7). Read PA0 first,
	// before anything can turn the SDI pins off.
	bool service = board_service_mode();

	// Reset flags of this boot (RM section 3.4.8, plan.md F7).
	uint32_t resetFlags = board_take_reset_flags();

	if ( service )
		sdi_init();
	else
	{
		board_debug_pins_to_uart(); // SDI off from here (until a reset with PA0 held)
		uart_init();
	}
	out_init();
	// The display init holds the CPU for some ms: do it before the PD
	// PHY starts, so no PD message waits for it.
	i2c_init();
	display_init( 0 );
	buttons_init();
	phy_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, resetFlags );
	// Settings from the flash record (control panel D40, D41, D50): the
	// limits go to the policy; the presets and the readback switch stay in
	// the settings snapshot.
	settings_init( &flash_port );
	settings_t set;
	int limLoad = settings_load( &set );
	ctl_load_limits( &set.lim );
	console_init();
	uint32_t t0 = phy_now_ms();
	keys_init( buttons_raw(), t0 ); // keys held at reset: no event
	panel_init( t0 );

	out_printf( "pps-ctrl %s build %s\r\n", FW_VERSION, BUILD_DATE );
	if ( PPS_V_FLOOR_MV > 0u )
		out_printf( "PPS voltage floor %u mV\r\n", (unsigned)PPS_V_FLOOR_MV );
	if ( display_addr() )
		out_printf( "Display at I2C 0x%02x\r\n", (unsigned)display_addr() );
	else
		out_puts( "No display found at I2C 0x3c or 0x3d\r\n" );
	if ( limLoad == SET_LOAD_BLANK )
		out_puts( "Limits: no saved data, off\r\n" );
	else if ( limLoad == SET_LOAD_BAD )
		out_puts( "Limits: saved data not valid, off\r\n" );
	else if ( limLoad == SET_LOAD_V1 )
		out_puts( "Settings: v1 record, presets set to the defaults\r\n" );
	out_puts( "Type help for the commands.\r\n" );

	while ( 1 )
	{
		uint32_t now = phy_now_ms();
		pe_step( &s_pe, now ); // PD first
		if ( service )
			sdi_poll( console_rx_byte, out_take );
		else
			uart_poll( uart_rx, out_take );
		console_poll();
		key_ev_t ev;
		if ( keys_step( buttons_raw(), now, &ev ) )
			panel_key( &ev, now );
		panel_step( now );
		settings_step( now ); // at most one flash step, in a quiet PD time
		display_set_dim( panel_dim() ); // D57
		display_poll( panel_gfx(), now ); // one chunk at most, last
	}
}
