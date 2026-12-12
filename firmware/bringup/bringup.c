// S1 bring-up firmware: a USB CDC ACM port with one command.
//
// Command "v" (a line that ends with "\n") gives two lines:
//   BRINGUP <version> <build date>
//   END
// Command "bootloader" gives "BOOTLOADER method=<n>" and "END". Then the
// firmware disconnects from USB and starts the USB ISP bootloader (plan S6,
// decision D25).
// Each reply ends with the line "END". A different line gives "ERR ..." and
// then "END".
//
// The firmware has no PD code and no LED code. It has no ch32fun print back
// end (decision D19).
//
// Based on ch32fun examples_usb/USBFS/usbfs_cdc_tty and usbfs_cdc_uart
// (MIT licence, see ../ch32fun/LICENSE).

#include "ch32fun.h"
#include <string.h>
#include "fsusb.h"

#ifndef BRINGUP_VERSION
#define BRINGUP_VERSION "0.0"
#endif
#ifndef BUILD_DATE
#define BUILD_DATE "unknown"
#endif

// Bootloader start method (decision D25, plan F8):
// 1 = ch32fun funRebootToBootloader(), 2 = WCH EVT sequence.
#ifndef BOOT_METHOD
#define BOOT_METHOD 1
#endif
#if BOOT_METHOD == 1
#define BOOT_METHOD_STR "1"
#elif BOOT_METHOD == 2
#define BOOT_METHOD_STR "2"
#else
#error BOOT_METHOD must be 1 or 2
#endif

#define CDC_EP_OUT 2 // bulk OUT, host to device
#define CDC_EP_IN  3 // bulk IN, device to host

// Time to wait for the host to take one packet. After this time the writer
// stops and drops the rest of the reply. Unit: 100 us steps.
#define CDC_TX_TIMEOUT_STEPS 2000 // 200 ms

#define LINE_MAX 64

// Command line from the host. The USB interrupt writes it. The main loop
// reads it when line_ready is 1.
static volatile uint8_t line_buf[LINE_MAX];
static volatile int line_len;
static volatile uint8_t line_ready;
static volatile uint8_t line_overflow;

// CDC line coding. The host sets it and reads it back. The firmware does not
// use it, because the port is not a real UART.
static uint8_t line_coding[7] = { 0x00, 0xC2, 0x01, 0x00, 0x00, 0x00, 0x08 }; // 115200 8N1

// fsusb.c calls this after an IN transfer on an endpoint is complete.
// Return 0: no more data now (NAK). The writer sends the next packet.
int HandleInRequest( struct _USBState *ctx, int endp, uint8_t *data, int len )
{
	(void)ctx; (void)endp; (void)data; (void)len;
	return 0;
}

// fsusb.c calls this for OUT data on EP0 (control) and on the data endpoint.
void HandleDataOut( struct _USBState *ctx, int endp, uint8_t *data, int len )
{
	if( endp == 0 )
	{
		// Keep the line coding. Then set the length to 0, so that fsusb.c
		// sends the status stage. If not, every later send fails.
		if( ctx->USBFS_SetupReqCode == CDC_SET_LINE_CODING && len >= (int)sizeof( line_coding ) )
			memcpy( line_coding, data, sizeof( line_coding ) );
		ctx->USBFS_SetupReqLen = 0;
		return;
	}

	if( endp != CDC_EP_OUT || line_ready )
		return;

	for( int i = 0; i < len; i++ )
	{
		uint8_t c = data[i];
		if( c == '\r' )
			continue;
		if( c == '\n' )
		{
			// One full line. Stop OUT data until the main loop has read it.
			// The bytes after "\n" in this packet are not used.
			line_ready = 1;
			USBFS_SendNAK( CDC_EP_OUT, 0 );
			return;
		}
		if( line_len < LINE_MAX - 1 )
			line_buf[line_len++] = c;
		else
			line_overflow = 1;
	}
}

// fsusb.c calls this for class and vendor requests on EP0.
int HandleSetupCustom( struct _USBState *ctx, int setup_code )
{
	if( !( ctx->USBFS_SetupReqType & USB_REQ_TYP_CLASS ) )
		return 0; // STALL

	switch( setup_code )
	{
	case CDC_SET_LINE_CODING:
	case CDC_SET_LINE_CTLSTE:
	case CDC_SEND_BREAK:
		return ctx->USBFS_SetupReqLen ? ctx->USBFS_SetupReqLen : -1;
	case CDC_GET_LINE_CODING:
		ctx->pCtrlPayloadPtr = line_coding;
		if( ctx->USBFS_SetupReqLen > (int)sizeof( line_coding ) )
			ctx->USBFS_SetupReqLen = sizeof( line_coding );
		return ctx->USBFS_SetupReqLen;
	default:
		return 0; // STALL
	}
}

// Send one packet (0 to 64 bytes) on the IN endpoint.
// Return 0 if the packet is sent. Return -1 at timeout or if the host has not
// configured the device.
static int cdc_send_packet( const uint8_t *buf, int len )
{
	for( int step = 0; step < CDC_TX_TIMEOUT_STEPS; step++ )
	{
		if( !USBFSCTX.USBFS_DevEnumStatus )
			return -1;
		// Only 0 is a success. Other values tell that the endpoint or EP0
		// is busy.
		if( USBFS_SendEndpointNEW( CDC_EP_IN, (uint8_t *)buf, len, 1 ) == 0 )
			return 0;
		Delay_Us( 100 );
	}
	return -1;
}

// The one CDC writer (decision D19). It sends the buffer in packets of up to
// 64 bytes. If the last packet has 64 bytes, it sends a zero-length packet
// after it, so that the host ends the transfer.
// Return 0 if all data is sent, or -1 if it stopped.
static int cdc_write( const char *buf, int len )
{
	int last = 0;
	while( len > 0 )
	{
		int n = len > USBFS_PACKET_SIZE ? USBFS_PACKET_SIZE : len;
		if( cdc_send_packet( (const uint8_t *)buf, n ) )
			return -1;
		buf += n;
		len -= n;
		last = n;
	}
	if( last == USBFS_PACKET_SIZE )
		return cdc_send_packet( 0, 0 );
	return 0;
}

static void cdc_puts( const char *s )
{
	cdc_write( s, strlen( s ) );
}

// Wait until the host has taken the last IN packet. Return 0 if it did, or
// -1 at timeout.
static int cdc_wait_sent( void )
{
	for( int step = 0; step < CDC_TX_TIMEOUT_STEPS; step++ )
	{
		if( !USBFSCTX.endpoints[CDC_EP_IN].busy )
			return 0;
		Delay_Us( 100 );
	}
	return -1;
}

// Stop USB so that the host sees a disconnect. fsusb.c has no USB stop for
// the CH32X035 (USBFSReset() is empty), so this function does it.
// Same steps as cdc_disconnect() in ../pd-detect/usb_cdc.c.
static void cdc_disconnect( void )
{
	NVIC_DisableIRQ( USB_IRQn );
	// Remove the D+ pull-up of the USB module and of the AFIO pull-up control.
	USBFS->BASE_CTRL &= ~USBFS_UC_DEV_PU_EN;
	AFIO->CTLR &= ~( UDP_PUE_MASK | UDM_PUE_MASK | USB_IOEN );
	// Reset the USB module.
	USBFS->BASE_CTRL = USBFS_UC_RESET_SIE | USBFS_UC_CLR_ALL;
	USBFS->BASE_CTRL = 0x00;
	// PC16 (D-) and PC17 (D+): floating input. USBFSSetup() set a GPIO
	// pull-up on PC17.
	GPIOC->BCR = 1 << 17;
	GPIOC->CFGXR = ( GPIOC->CFGXR & ~( ( 0xfu << ( 4 * 0 ) ) | ( 0xfu << ( 4 * 1 ) ) ) ) |
		( GPIO_CFGLR_IN_FLOAT << ( 4 * 0 ) ) | ( GPIO_CFGLR_IN_FLOAT << ( 4 * 1 ) );
}

// Start the USB ISP bootloader. Does not return.
// Same steps as EnterBootloader() in ../pd-detect/main.c.
static void enter_bootloader( void )
{
	// Disconnect, then wait so that the host sees the disconnect.
	cdc_disconnect();
	Delay_Ms( 100 );
	__disable_irq();

#if BOOT_METHOD == 2
	// WCH EVT SystemReset_StartMode(Start_Mode_BOOT) (ch32x035_flash.c lines
	// 751-764), then a software reset.
	if( FLASH->CTLR & FLASH_CTLR_LOCK )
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
	// ch32fun: BOOT key, BOOT_MODE bit, software reset (plan F8).
	funRebootToBootloader();
#endif
	while( 1 )
		;
}

static void handle_line( const char *line, int overflow )
{
	if( overflow )
		cdc_puts( "ERR line too long\nEND\n" );
	else if( strcmp( line, "v" ) == 0 )
		cdc_puts( "BRINGUP " BRINGUP_VERSION " " BUILD_DATE "\nEND\n" );
	else if( strcmp( line, "bootloader" ) == 0 )
	{
		cdc_puts( "BOOTLOADER method=" BOOT_METHOD_STR "\nEND\n" );
		cdc_wait_sent();
		enter_bootloader();
	}
	else
		cdc_puts( "ERR unknown command\nEND\n" );
}

int main()
{
	SystemInit();
	funGpioInitAll();
	USBFSSetup();

	char line[LINE_MAX];
	while( 1 )
	{
		if( !line_ready )
			continue;

		// Copy the line, then let the host send the next one.
		int n = line_len;
		for( int i = 0; i < n; i++ )
			line[i] = line_buf[i];
		line[n] = 0;
		int overflow = line_overflow;
		line_len = 0;
		line_overflow = 0;
		line_ready = 0;
		USBFS_SendACK( CDC_EP_OUT, 0 );

		handle_line( line, overflow );
	}
}
