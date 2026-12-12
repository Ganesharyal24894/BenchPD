// USB CDC ACM port of the pd-detect firmware. See usb_cdc.h.
//
// FUNCONF_USE_USBPRINTF is 0 (decision D19), so fsusb.c does not compile its
// own handlers. This file gives the three handlers that fsusb.c calls
// (FUSB_USER_HANDLERS = 1 in usb_config.h). They do the same work as the
// handlers in fsusb.c, and they also keep the CDC line coding.
//
// Based on ch32fun examples_usb/USBFS/usbfs_cdc_tty and extralibs/fsusb.c
// (MIT licence, see ../ch32fun/LICENSE).

#include "ch32fun.h"
#include <stdarg.h>
#include <string.h>
#include "fsusb.h"
#include "usb_cdc.h"

#define CDC_EP_OUT 2 // bulk OUT, host to device
#define CDC_EP_IN  3 // bulk IN, device to host

// Wait step of the writer, in us.
#define CDC_TX_STEP_US 100

// Command line from the host. The USB interrupt writes it. The main loop
// reads it when line_ready is 1.
static volatile uint8_t line_buf[CDC_LINE_MAX];
static volatile int line_len;
static volatile uint8_t line_ready;
static volatile uint8_t line_overflow;

// CDC line coding. The host sets it and reads it back. The firmware does not
// use it, because the port is not a real UART. Default: 115200 8N1.
static uint8_t line_coding[7] = { 0x00, 0xC2, 0x01, 0x00, 0x00, 0x00, 0x08 };

// DTR state from CDC SET_CONTROL_LINE_STATE (bit 0 of wValue). Linux sets
// DTR = 1 when a program opens the port and DTR = 0 when it closes the port.
// The writer stops a reply when DTR goes to 0, and sends no reply while DTR
// is 0. Thus a reply for a closed port does not go to the next program that
// opens the port (board test, plan S4).
static volatile uint8_t s_dtr;
static volatile uint8_t s_dtrKnown;   // 1 after the first SET_CONTROL_LINE_STATE
static volatile uint8_t s_dtrDropped; // DTR went from 1 to 0 during a reply

// Writer state. Only the main loop uses it.
static uint8_t tx_buf[USBFS_PACKET_SIZE];
static int tx_len;
static uint8_t tx_last_full; // 1 if the last packet sent had 64 bytes
static uint8_t tx_stopped;   // 1 if the writer stopped the current reply

// fsusb.c calls this after an IN transfer on an endpoint is complete.
// Return 0: no more data now (NAK). The writer sends the next packet.
int HandleInRequest( struct _USBState *ctx, int endp, uint8_t *data, int len )
{
	(void)ctx;
	(void)endp;
	(void)data;
	(void)len;
	return 0;
}

// fsusb.c calls this for OUT data on EP0 (control) and on the data endpoint.
void HandleDataOut( struct _USBState *ctx, int endp, uint8_t *data, int len )
{
	if( endp == 0 )
	{
		// Keep the line coding. Then set the length to 0, so that fsusb.c
		// sends the status stage.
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
			// One full line. Send NAK on OUT until the main loop reads the
			// line. The bytes after "\n" in this packet are not used.
			line_ready = 1;
			USBFS_SendNAK( CDC_EP_OUT, 0 );
			return;
		}
		if( line_len < CDC_LINE_MAX )
			line_buf[line_len++] = c;
		else
			line_overflow = 1;
	}
}

// fsusb.c calls this for class and vendor requests on EP0.
// Return 0 to send STALL.
int HandleSetupCustom( struct _USBState *ctx, int setup_code )
{
	if( !( ctx->USBFS_SetupReqType & USB_REQ_TYP_CLASS ) )
		return 0;

	switch( setup_code )
	{
	case CDC_SET_LINE_CTLSTE:
	{
		uint8_t dtr = ctx->USBFS_IndexValue & 1;
		if( s_dtr && !dtr )
		{
			s_dtrDropped = 1;
			// Drop a part line of the closed port.
			if( !line_ready )
			{
				line_len = 0;
				line_overflow = 0;
			}
		}
		s_dtr = dtr;
		s_dtrKnown = 1;
		return ctx->USBFS_SetupReqLen ? ctx->USBFS_SetupReqLen : -1;
	}
	case CDC_SET_LINE_CODING:
	case CDC_SEND_BREAK:
		return ctx->USBFS_SetupReqLen ? ctx->USBFS_SetupReqLen : -1;
	case CDC_GET_LINE_CODING:
		ctx->pCtrlPayloadPtr = line_coding;
		if( ctx->USBFS_SetupReqLen > (int)sizeof( line_coding ) )
			ctx->USBFS_SetupReqLen = sizeof( line_coding );
		return ctx->USBFS_SetupReqLen;
	default:
		return 0;
	}
}

void cdc_init( void )
{
	USBFSSetup();
}

int cdc_get_line( char *buf )
{
	if( !line_ready )
		return -1;

	int n = line_len;
	for( int i = 0; i < n; i++ )
		buf[i] = line_buf[i];
	buf[n] = 0;
	int overflow = line_overflow;

	// Clear the line, then let the host send the next one.
	line_len = 0;
	line_overflow = 0;
	line_ready = 0;
	USBFS_SendACK( CDC_EP_OUT, 0 );

	return overflow ? -2 : n;
}

// Send one packet (0 to 64 bytes) on the IN endpoint. Wait until the
// endpoint is free. Return 0 if the packet is sent, or -1 at timeout or if the
// host has not configured the device.
static int cdc_send_packet( const uint8_t *buf, int len )
{
	for( int step = 0; step < CDC_TX_TIMEOUT_MS * ( 1000 / CDC_TX_STEP_US ); step++ )
	{
		if( !USBFSCTX.USBFS_DevEnumStatus || s_dtrDropped )
			return -1;
		// Only 0 is a success. Other values tell that the endpoint or EP0
		// is busy.
		if( USBFS_SendEndpointNEW( CDC_EP_IN, (uint8_t *)buf, len, 1 ) == 0 )
			return 0;
		Delay_Us( CDC_TX_STEP_US );
	}
	return -1;
}

// Take back an IN packet that the host did not read. Without this, the
// packet stays ready in the endpoint, and the host gets these old bytes at
// the start of the next reply.
static void cdc_cancel_packet( void )
{
	NVIC_DisableIRQ( USB_IRQn );
	UEP_CTRL_TX( CDC_EP_IN ) = ( UEP_CTRL_TX( CDC_EP_IN ) & ~USBFS_UEP_T_RES_MASK ) | USBFS_UEP_T_RES_NAK;
	UEP_CTRL_LEN( CDC_EP_IN ) = 0;
	USBFSCTX.endpoints[CDC_EP_IN].busy = 0;
	NVIC_EnableIRQ( USB_IRQn );
}

// Send the bytes in tx_buf as one packet.
static int cdc_flush_packet( void )
{
	if( cdc_send_packet( tx_buf, tx_len ) )
	{
		tx_stopped = 1;
		tx_len = 0;
		cdc_cancel_packet();
		return -1;
	}
	tx_last_full = ( tx_len == USBFS_PACKET_SIZE );
	tx_len = 0;
	return 0;
}

void cdc_reply_begin( void )
{
	tx_len = 0;
	tx_last_full = 0;
	s_dtrDropped = 0;
	// No reply when the host has closed the port.
	tx_stopped = ( s_dtrKnown && !s_dtr ) ? 1 : 0;
}

int cdc_write( const char *buf, int len )
{
	if( tx_stopped )
		return -1;
	while( len > 0 )
	{
		int n = USBFS_PACKET_SIZE - tx_len;
		if( n > len )
			n = len;
		memcpy( tx_buf + tx_len, buf, n );
		tx_len += n;
		buf += n;
		len -= n;
		if( tx_len == USBFS_PACKET_SIZE && cdc_flush_packet() )
			return -1;
	}
	return 0;
}

int cdc_puts( const char *s )
{
	return cdc_write( s, strlen( s ) );
}

int cdc_printf( const char *fmt, ... )
{
	char line[96];
	va_list va;
	va_start( va, fmt );
	int n = mini_vsnprintf( line, sizeof( line ), fmt, va );
	va_end( va );
	if( n < 0 )
		return -1;
	if( n > (int)sizeof( line ) - 1 )
		n = sizeof( line ) - 1;
	return cdc_write( line, n );
}

int cdc_reply_end( void )
{
	if( tx_stopped )
		return -1;
	// A short packet ends the transfer on the host. If the last packet had
	// 64 bytes and no data is left, send a zero-length packet.
	if( ( tx_len > 0 || tx_last_full ) && cdc_flush_packet() )
		return -1;
	// Wait until the host has read the last packet. If it does not, take the
	// packet back, so that the next reply does not start with it.
	if( cdc_wait_sent() )
	{
		cdc_cancel_packet();
		return -1;
	}
	return 0;
}

int cdc_wait_sent( void )
{
	for( int step = 0; step < CDC_TX_TIMEOUT_MS * ( 1000 / CDC_TX_STEP_US ); step++ )
	{
		if( !USBFSCTX.endpoints[CDC_EP_IN].busy )
			return 0;
		if( s_dtrDropped )
			return -1;
		Delay_Us( CDC_TX_STEP_US );
	}
	return -1;
}

void cdc_disconnect( void )
{
	// fsusb.c has no USB stop for the CH32X035 (USBFSReset() is empty), so
	// this function does it.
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
