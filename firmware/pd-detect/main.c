/*
 * Example USB-PD Sink
 * 2025-06-21 Bogdan Ionescu
 *
 * pd-detect firmware, based on the example above (ch32fun
 * examples_x035/usbpd_sink/usbpd_sink.c, MIT licence, see ../ch32fun/LICENSE).
 *
 * - The firmware never sends a PD message: no GoodCRC, no Request, nothing
 *   (decisions D3, D7). tools/check_firmware.sh checks this on each build.
 * - The debugger wait, the debugger input, the interactive commands and the
 *   voltage cycling loop of the example are removed.
 * - The board talks to the laptop over USB CDC ACM only (decisions D17-D21).
 *
 * Boot sequence (decisions D8, D23, D24):
 * 1. Read and clear the reset flags.
 * 2. Read the log. Write the boot entry (not when the loop cap is active).
 * 3. Start USB, then start the PD capture.
 * 4. At the capture end, turn off the PD interrupt and write the capture
 *    entry.
 * 5. Serve the USB commands. Commands that arrive before the capture end
 *    wait until the capture end.
 *
 * Commands (one text line each, ends with "\n"). Each reply ends with a line
 * that starts with "END". The firmware ignores all other lines and sends no
 * reply to them. Thus a tty echo of a reply cannot start a loop.
 * - "info": firmware data, reset flags, log state, result of this boot.
 * - "dump": all records (plan S4, S5).
 * - "erase all records": erase the log area.
 * - "bootloader": start the USB ISP bootloader (plan S6, decision D25).
 * - "peek": the first 16 words of the first free page (plan S4, U6).
 *
 * Build options: BOOT_METHOD, CRC_CHECK, LOG_TEST, LOOP_TEST (see Makefile).
 */
#include "ch32fun.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "log_store.h"
#include "pd_listen.h"
#include "pd_types.h"
#include "report.h"
#include "usb_cdc.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0"
#endif
#ifndef BUILD_DATE
#define BUILD_DATE "unknown"
#endif
// Bootloader start method (decision D25): 1 = funRebootToBootloader(),
// 2 = WCH EVT SystemReset_StartMode(Start_Mode_BOOT), then a software reset.
#ifndef BOOT_METHOD
#define BOOT_METHOD 1
#endif
#if BOOT_METHOD != 1 && BOOT_METHOD != 2
#error BOOT_METHOD must be 1 or 2
#endif
// CRC_CHECK=0 builds do not check the PD CRC (flag CRC_NOT_CHECKED, D11).
#ifndef CRC_CHECK
#define CRC_CHECK 1
#endif
#ifndef LOG_TEST
#define LOG_TEST 0
#endif
// LOOP_TEST=1 (test build only, an addition to plan S4): after a boot entry
// for sequence number 1 to 8 is written, reset at once. After an erase, this
// gives 8 boot-only records, then a 9th boot with the loop cap active (D24),
// with no replug.
#ifndef LOOP_TEST
#define LOOP_TEST 0
#endif
#define LOOP_TEST_RESETS 8u

static volatile uint32_t s_systickCount = 0;

// RCC_RSTSCKR at boot (F7). main() reads it before it clears the flags.
static uint32_t s_resetFlags = 0;

// State of this boot.
static uint32_t s_seq;
static bool s_loopCap;     // loop cap was active at boot: no boot entry
static int s_bootWrite;    // result of log_append() for the boot entry
static int s_captureWrite; // result of log_append() for the capture entry
static log_page_t s_page;  // page buffer for the boot entry
static log_page_t s_capture;

static void SysTick_Init( void );

static const char *write_result_name( int r )
{
	switch ( r )
	{
	case 0: return "written";
	case -1: return "not written (log full)";
	case -2: return "WRITE ERROR";
	case 1: return "not written (loop cap)";
	default: return "unknown";
	}
}

/**
 * @brief  Write the boot entry (D22, D24)
 * @param  None
 * @return None
 */
static void WriteBootEntry( void )
{
	memset( &s_page, 0, sizeof( s_page ) );
	s_page.boot.resetFlags = s_resetFlags;
	strncpy( s_page.boot.fwVersion, FW_VERSION, sizeof( s_page.boot.fwVersion ) );
	strncpy( s_page.boot.buildDate, BUILD_DATE, sizeof( s_page.boot.buildDate ) );
	s_bootWrite = log_append( &s_page, LOG_KIND_BOOT, s_seq );
}

/**
 * @brief  Send the reply to "info"
 * @param  None
 * @return None
 */
static void CmdInfo( void )
{
	cdc_puts( "INFO PD-Detect\r\n" );
	cdc_puts( "VERSION " FW_VERSION "\r\n" );
	cdc_puts( "BUILD " BUILD_DATE "\r\n" );
	cdc_printf( "OPTIONS boot_method=%d crc_check=%d log_test=%d loop_test=%d\r\n", BOOT_METHOD, CRC_CHECK,
		LOG_TEST, LOOP_TEST );
	cdc_printf( "RESET 0x%08lx", (unsigned long)s_resetFlags );
	report_reset_flags( s_resetFlags );
	cdc_puts( "\r\n" );
	cdc_printf( "LOG start=0x%08lx end=0x%08lx pages=%lu\r\n", (unsigned long)LOG_START, (unsigned long)LOG_END,
		(unsigned long)LOG_PAGES );
	cdc_printf( "LOG used=%lu free=%lu write_errors=%lu next_seq=%lu\r\n", (unsigned long)log_used_pages(),
		(unsigned long)log_free_pages(), (unsigned long)log_write_errors(), (unsigned long)log_next_seq() );
	if ( log_full() )
		cdc_puts( "LOG FULL\r\n" );
	// The loop cap of this boot ends when the capture entry is written. So
	// show it also when it was active at boot.
	if ( log_loop_cap_active() )
		cdc_puts( "LOOP CAP ACTIVE\r\n" );
	else if ( s_loopCap )
		cdc_puts( "LOOP CAP ACTIVE at this boot (no boot entry written)\r\n" );
	cdc_printf( "THIS_BOOT seq=%lu boot_entry=%s\r\n", (unsigned long)s_seq,
		write_result_name( s_loopCap ? 1 : s_bootWrite ) );
	cdc_printf( "THIS_BOOT capture_entry=%s status=%s\r\n", write_result_name( s_captureWrite ),
		report_status_name( s_capture.cap.status ) );
	cdc_puts( "END\r\n" );
}

/**
 * @brief  Send the reply to "peek": the first 16 words of the first free page
 * @param  None
 * @return None
 */
static void CmdPeek( void )
{
	if ( log_full() )
	{
		cdc_puts( "PEEK none (log full)\r\nEND\r\n" );
		return;
	}
	uint32_t addr = log_page_addr( log_used_pages() );
	const volatile uint32_t *w = (const volatile uint32_t *)addr;
	cdc_printf( "PEEK 0x%08lx\r\n", (unsigned long)addr );
	for ( int i = 0; i < 16; i += 4 )
		cdc_printf( "WORDS %08lx %08lx %08lx %08lx\r\n", (unsigned long)w[i], (unsigned long)w[i + 1],
			(unsigned long)w[i + 2], (unsigned long)w[i + 3] );
	cdc_puts( "END\r\n" );
}

/**
 * @brief  Erase the log area, then reply
 * @param  None
 * @return None
 */
static void CmdErase( void )
{
	uint32_t n = log_erase_all();
	cdc_printf( "ERASED %lu pages\r\nEND\r\n", (unsigned long)n );
}

/**
 * @brief  Start the USB ISP bootloader (decision D25). Does not return.
 * @param  None
 * @return None
 */
static void EnterBootloader( void )
{
	// Stop USB, so that the host sees a disconnect. Then wait, so that the
	// host has time to see it.
	cdc_disconnect();
	Delay_Ms( 100 );
	__disable_irq();

#if BOOT_METHOD == 2
	// WCH EVT SystemReset_StartMode(Start_Mode_BOOT) (ch32x035_flash.c lines
	// 751-764), then a software reset.
	if ( FLASH->CTLR & FLASH_CTLR_LOCK )
	{
		FLASH->KEYR = FLASH_KEY1;
		FLASH->KEYR = FLASH_KEY2;
	}
	FLASH->BOOT_MODEKEYR = FLASH_KEY1;
	FLASH->BOOT_MODEKEYR = FLASH_KEY2;
	FLASH->STATR &= ~( 1u << 14 );
	FLASH->STATR |= ( 1u << 14 );
	FLASH->CTLR |= FLASH_CTLR_LOCK;
	NVIC_SystemReset();
#else
	// ch32fun: BOOT key, BOOT_MODE bit, software reset (F8).
	funRebootToBootloader();
#endif
	while ( 1 )
		;
}

/**
 * @brief  Do one command line from the host
 * @param  line - the line, without "\r" and "\n"
 * @return None
 */
static void HandleCommand( const char *line )
{
	if ( strcmp( line, "info" ) == 0 )
	{
		cdc_reply_begin();
		CmdInfo();
		cdc_reply_end();
	}
	else if ( strcmp( line, "dump" ) == 0 )
	{
		cdc_reply_begin();
		report_dump();
		cdc_reply_end();
	}
	else if ( strcmp( line, "erase all records" ) == 0 )
	{
		cdc_reply_begin();
		CmdErase();
		cdc_reply_end();
	}
	else if ( strcmp( line, "peek" ) == 0 )
	{
		cdc_reply_begin();
		CmdPeek();
		cdc_reply_end();
	}
	else if ( strcmp( line, "bootloader" ) == 0 )
	{
		cdc_reply_begin();
		cdc_printf( "BOOTLOADER method=%d\r\nEND\r\n", BOOT_METHOD );
		cdc_reply_end();
		cdc_wait_sent();
		EnterBootloader();
	}
	// Ignore all other lines (see the file header).
}

/**
 * @brief  Application entry point
 * @param  None
 * @return None
 */
int main( void )
{
	SystemInit();

	// Keep the reset flags of this boot, then clear them for the next boot.
	s_resetFlags = RCC->RSTSCKR;
	RCC->RSTSCKR |= RCC_RMVF;

	SysTick_Init();
	pd_time_init( SysTick->CNTL );

	// Boot entry before PD and USB start (D23).
	log_init();
	s_seq = log_next_seq();
	s_loopCap = log_loop_cap_active();
	if ( !s_loopCap )
		WriteBootEntry();
#if LOOP_TEST
	if ( !s_loopCap && s_bootWrite == 0 && s_seq <= LOOP_TEST_RESETS )
		NVIC_SystemReset();
#endif

	cdc_init();

	// PD capture (D8). No command is served before the capture end.
	pd_listen_start( &s_capture.cap, CRC_CHECK != 0 );
	while ( !pd_listen_poll( &s_capture.cap ) )
		;

	// Capture entry after the PD interrupt is off (D23).
	if ( s_loopCap )
		s_capture.cap.flags |= CAP_FLAG_NO_BOOT_ENTRY;
	s_captureWrite = log_append( &s_capture, LOG_KIND_CAPTURE, s_seq );

	char line[CDC_LINE_MAX + 1];
	while ( 1 )
	{
		// A line that is too long gives -2. The firmware ignores it.
		if ( cdc_get_line( line ) >= 0 )
		{
			HandleCommand( line );
		}
	}
}

/**
 * @brief  Enable the SysTick module
 * @param  None
 * @return None
 */
static void SysTick_Init( void )
{
	// Disable default SysTick behavior
	SysTick->CTLR = 0;

	// Enable the SysTick IRQ
	NVIC_EnableIRQ( SysTick_IRQn );

	uint64_t CNT = SysTick->CNTL | ( (uint64_t)SysTick->CNTH << 32 );
	CNT += ( FUNCONF_SYSTEM_CORE_CLOCK / 1000 ) - 1; // 1ms tick

	// Trigger an interrupt in 1ms
	SysTick->CMPL = (uint32_t)( CNT & 0xFFFFFFFF );
	SysTick->CMPH = (uint32_t)( CNT >> 32 );

	// Start at zero
	s_systickCount = 0;

	// Enable SysTick counter, IRQ, HCLK/1
	SysTick->CTLR = SYSTICK_CTLR_STE | SYSTICK_CTLR_STIE | SYSTICK_CTLR_STCLK;
}

/**
 * @brief  SysTick interrupt handler
 * @param  None
 * @return None
 * @note   INTERRUPT_DECORATOR is the plain "interrupt" attribute, because
 *         FUNCONF_ENABLE_HPE is 0 (decision D19).
 */
void SysTick_Handler( void ) INTERRUPT_DECORATOR;
void SysTick_Handler( void )
{
	uint64_t CNT = SysTick->CNTL | ( (uint64_t)SysTick->CNTH << 32 );
	CNT += ( FUNCONF_SYSTEM_CORE_CLOCK / 1000 ) - 1; // 1ms tick

	// Trigger an interrupt in 1ms
	SysTick->CMPL = (uint32_t)( CNT & 0xFFFFFFFF );
	SysTick->CMPH = (uint32_t)( CNT >> 32 );

	// Clear IRQ
	SysTick->SR = 0;

	// Update counter
	s_systickCount++;
}
