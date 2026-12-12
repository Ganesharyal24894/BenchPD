// USB CDC ACM port of the pd-detect firmware (decisions D17, D19, D20).
//
// - cdc_init() starts the USB device (fsusb.c).
// - cdc_get_line() gives one command line from the host.
// - cdc_reply_begin(), cdc_puts(), cdc_printf() and cdc_reply_end() send one
//   reply. This is the one CDC writer of the firmware.
//
// Writer rules:
// - The writer waits for the IN endpoint. It does not drop a packet.
// - If the host does not take a packet in CDC_TX_TIMEOUT_MS, the writer stops
//   the reply. All later writes of the same reply send nothing. The host then
//   gets no "END" line and knows that the reply is not complete. The writer
//   also takes back the packet that the host did not read, so that the next
//   reply does not start with old bytes.
// - cdc_reply_end() sends the last part of the reply. If the last packet has
//   64 bytes, it also sends a zero-length packet, so that the host gets the
//   data at once. Then it waits until the host has read the last packet, and
//   takes the packet back if the host does not read it.
// - When the host closes the port (DTR = 0), the writer stops the current
//   reply at once and sends no new reply until the port is open again.
//
// Based on ch32fun examples_usb/USBFS/usbfs_cdc_tty and extralibs/fsusb.c
// (MIT licence, see ../ch32fun/LICENSE).

#ifndef USB_CDC_H
#define USB_CDC_H

#include <stdint.h>

// Maximum length of one command line, without the end of line.
#define CDC_LINE_MAX 63

// Time for the host to take one IN packet, in ms.
#define CDC_TX_TIMEOUT_MS 200

void cdc_init( void );

// Copy one full command line (without "\r" and "\n") to buf, as a C string.
// buf must hold CDC_LINE_MAX + 1 bytes.
// Return the line length, or -1 if no full line is ready.
// A line that is longer than CDC_LINE_MAX is dropped. Return -2 for it.
int cdc_get_line( char *buf );

// Start a new reply. This clears the stop state of the last reply.
void cdc_reply_begin( void );

// Add text to the reply. Return 0, or -1 if the reply is stopped.
int cdc_write( const char *buf, int len );
int cdc_puts( const char *s );
int cdc_printf( const char *fmt, ... ) __attribute__( ( format( printf, 1, 2 ) ) );

// Send the rest of the reply. Return 0 if the full reply is sent, or -1 if
// the writer stopped it.
int cdc_reply_end( void );

// Wait until the host has read the last IN packet. Return 0, or -1 at
// timeout (CDC_TX_TIMEOUT_MS).
int cdc_wait_sent( void );

// Stop the USB device and remove the D+ pull-up, so that the host sees a
// disconnect. USB does not work after this call.
void cdc_disconnect( void );

#endif
