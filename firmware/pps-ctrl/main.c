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
 *    in service mode (encoder switch PA5 pressed at reset).
 * 3. In PPS mode, send the same PPS Request each 5 s (keep-alive).
 * 4. Control panel: SSD1306 display (I2C, PB1/PB3) and a rotary encoder
 *    with a switch (PA0, PA1, PA5); see notes/control-panel/plan.md.
 *
 * Main loop rules:
 * - No step waits for the debugger. sdi_poll() returns at once when no
 *   host reads the link.
 * - Text is printed into a RAM ring only, never in the PD interrupt and
 *   never before a time-critical send.
 * - No sleep or WFI: the debug module must stay available.
 * - Order in a pass (control panel D23): PD first, the terminal, encoder
 *   and panel, then at most one display chunk last (the longest step).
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
#include "board/display.h"
#include "board/encoder.h"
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

#ifdef ENCODER_PROBE
// Encoder measurement (make probe, README.md): one line when the knob and
// the switch have been still for 100 ms after a change, and one line for
// each press and hold. raw = the TIM2 counter, total = counts since the
// start, step = counts since the last line, clicks = sum of the KEV_TURN
// steps since the start (right is positive), t = ms. At boot, one line with
// the result of board_service_mode(). Not in the normal image.
static void probe_step( const key_ev_t *ev, bool down, uint16_t count, uint32_t now )
{
	static uint16_t last;
	static bool lastDown, open;
	static int32_t total, shown, clicks;
	static uint32_t ms;
	if ( ev && ev->kind == KEV_TURN )
		clicks += ev->steps;
	else if ( ev )
		out_printf( "KNOB t=%u %s\r\n", (unsigned)now, ev->kind == KEV_SHORT ? "press" : "hold" );
	if ( count != last || down != lastDown )
	{
		total += (int16_t)( count - last );
		last = count;
		lastDown = down;
		ms = now;
		open = true;
	}
	if ( !open || (uint32_t)( now - ms ) < 100u )
		return;
	open = false;
	out_printf( "KNOB t=%u raw=%u total=%d step=%d clicks=%d sw=%s\r\n", (unsigned)now, (unsigned)count,
		(int)total, (int)( total - shown ), (int)clicks, down ? "down" : "up" );
	shown = total;
}
#endif

int main( void )
{
	SystemInit();

	// Service mode (knob pressed at reset, control panel D10, D67): SDI
	// stays on and the shell runs on the SDI terminal. Else the debug header
	// is the UART and the shell runs there (one console per boot, D7). Read
	// the switch (PA5) first, before anything can turn the SDI pins off.
	// Developer Mode uses this read. The probe image forces SDI on after
	// the read. The screen still follows the knob.
	bool knobHeld = board_service_mode();
	bool service = knobHeld;
#ifdef ENCODER_PROBE
	bool bootPressed = knobHeld; // what the normal image would use
	service = true; // the probe prints on the SDI terminal
#endif

	// Reset flags of this boot (RM section 3.4.8, plan.md F7).
	uint32_t resetFlags = board_take_reset_flags();

	if ( service )
		sdi_init();
	else
	{
		board_debug_pins_to_uart(); // SDI off from here (until a reset with the knob pressed)
		uart_init();
	}
	out_init();
	// The display and encoder init hold the CPU for some ms: do them before
	// the PD PHY starts, so no PD message waits for them.
	i2c_init();
	led_init();
	display_init( 0 );
	encoder_init();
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
	keys_init( encoder_down(), encoder_count(), t0 ); // knob pressed at reset: no event
	panel_init( t0, knobHeld );

	out_printf( "pps-ctrl %s build %s\r\n", FW_VERSION, BUILD_DATE );
	if ( PPS_V_FLOOR_MV > 0u )
		out_printf( "PPS voltage floor %u mV\r\n", (unsigned)PPS_V_FLOOR_MV );
	if ( limLoad == SET_LOAD_BLANK )
		out_puts( "Limits: no saved data, off\r\n" );
	else if ( limLoad == SET_LOAD_BAD )
		out_puts( "Limits: saved data not valid, off\r\n" );
	else if ( limLoad == SET_LOAD_V1 )
		out_puts( "Settings: v1 record, presets set to the defaults\r\n" );
#ifdef ENCODER_PROBE
	out_printf( "KNOB boot PA5=%s reset=0x%08x\r\n", bootPressed ? "pressed (normal image: SDI stays on)" :
		"not pressed (normal image: SDI off)", (unsigned)resetFlags );
#endif
	out_puts( "Type help for the commands.\r\n" );

	bool displayLine = false; // the display line is printed once
	// One address per pass. INA228 (SLYS021A): 0x40-0x4F, manufacturer ID
	// register 0x3E is 0x5449, device ID register 0x3F bits 15-4 are 0x228.
	uint8_t scanAddr = 0;
	bool inaFound = false;
	uint32_t ledPs = 0;
	uint32_t ledPps = 0;
	uint8_t ledScan = SCR_NONE;
	while ( 1 )
	{
		uint32_t now = phy_now_ms();
		pe_step( &s_pe, now ); // PD first
		// A finished command, not the PPS keep-alive: the charger sent
		// PS_RDY, or it answered Get_PPS_Status.
		if ( s_pe.c.psRdy != ledPs )
		{
			ledPs = s_pe.c.psRdy;
			if ( s_pe.reqReason != REQ_KEEPALIVE )
				led_ok();
		}
		if ( s_pe.c.ppsStRx != ledPps )
		{
			ledPps = s_pe.c.ppsStRx;
			led_ok();
		}
		if ( s_pe.srcCapResult == SCR_CAPS && ledScan != SCR_CAPS )
			led_ok();
		ledScan = s_pe.srcCapResult;
		led_step( now );
		if ( service )
			sdi_poll( console_rx_byte, out_take );
		else
			uart_poll( uart_rx, out_take );
		console_poll();
		bool down = encoder_down();
		uint16_t count = encoder_count();
		key_ev_t ev;
		bool got = keys_step( down, count, now, &ev );
		if ( got )
			panel_key( &ev, now );
#ifdef ENCODER_PROBE
		probe_step( got ? &ev : 0, down, count, now );
#endif
		panel_step( now );
		settings_step( now ); // at most one flash step, in a quiet PD time
		display_set_dim( panel_dim() ); // D57
		// Bus scan before the display chunk, so the two transfers do not overlap.
		if ( scanAddr < 0x78u )
		{
			if ( scanAddr < 0x08u )
			{
				scanAddr = 0x08u;
				out_puts( "I2C scan\r\n" );
			}
			uint8_t a = scanAddr++;
			if ( i2c_write( a, 0, 0 ) )
			{
				if ( a < 0x40u || a > 0x4Fu )
					out_printf( "I2C 0x%02x ack\r\n", (unsigned)a );
				else
				{
					uint8_t b[2];
					uint16_t mfg = 0, dev = 0;
					bool ok = i2c_read( a, 0x3Eu, b, 2 );
					if ( ok )
						mfg = (uint16_t)( ( (uint16_t)b[0] << 8 ) | b[1] );
					bool dok = ok && i2c_read( a, 0x3Fu, b, 2 );
					if ( dok )
						dev = (uint16_t)( ( (uint16_t)b[0] << 8 ) | b[1] );
					if ( dok && mfg == 0x5449u && ( dev >> 4 ) == 0x228u )
					{
						inaFound = true;
						out_printf( "I2C 0x%02x INA228 dev=%04x\r\n", (unsigned)a, (unsigned)dev );
					}
					else if ( dok )
						out_printf( "I2C 0x%02x ack mfg=%04x dev=%04x\r\n", (unsigned)a, (unsigned)mfg,
							(unsigned)dev );
					else
						out_printf( "I2C 0x%02x ack id unread\r\n", (unsigned)a );
				}
			}
			if ( scanAddr == 0x78u && !inaFound )
				out_puts( "INA228 not found\r\n" );
		}
		display_poll( panel_gfx(), now ); // one chunk at most, last
		// The display can answer some ms after the start: print the result when
		// it answers, or after the short retries.
		if ( !displayLine && ( display_addr() || now >= DISPLAY_START_MS ) )
		{
			displayLine = true;
			if ( display_addr() )
				out_printf( "Display at I2C 0x%02x\r\n", (unsigned)display_addr() );
			else
				out_puts( "No display found at I2C 0x3c or 0x3d\r\n" );
		}
	}
}
