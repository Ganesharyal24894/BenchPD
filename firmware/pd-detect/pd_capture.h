// Analysis of received PD messages (plan section S5; decisions D8, D11, D22).
//
// This part has no hardware access. pd_listen.c gives it the messages from
// the RAM ring, in the main loop. It fills one capture entry.

#ifndef PD_CAPTURE_H
#define PD_CAPTURE_H

#include <stdbool.h>
#include <stdint.h>

#include "log_format.h"

// Bytes kept per received message. A Source_Capabilities message with 7
// PDOs has 2 + 28 + 4 = 34 bytes.
#define PD_RX_KEEP 40u

// BMC_AUX values after a receive (F5, RM p.254).
#define PD_AUX_NONE  0u
#define PD_AUX_SOP   1u
#define PD_AUX_SOP1  2u // SOP' (or Hard Reset on IF_RX_RESET)
#define PD_AUX_SOP2  3u // SOP'' (or Cable Reset on IF_RX_RESET)

// PD message header fields (PD R3.2 Table 6.2).
#define PD_HDR_TYPE( h )     ( (h)&0x1Fu )
#define PD_HDR_DROLE( h )    ( ( (h) >> 5 ) & 1u )
#define PD_HDR_REV( h )      ( ( (h) >> 6 ) & 3u )
#define PD_HDR_PROLE( h )    ( ( (h) >> 8 ) & 1u )
#define PD_HDR_MSGID( h )    ( ( (h) >> 9 ) & 7u )
#define PD_HDR_NDO( h )      ( ( (h) >> 12 ) & 7u )
#define PD_HDR_EXT( h )      ( ( (h) >> 15 ) & 1u )
#define PD_DATA_SOURCE_CAPS  1u
#define PD_HDR_MSGID_MASK    0x0E00u

// One received message, as the interrupt handler stores it.
typedef struct
{
	uint8_t data[PD_RX_KEEP];
	uint16_t count; // BMC_BYTE_CNT, with the 4 CRC bytes (F5)
	uint8_t aux;    // BMC_AUX
	uint8_t reserved;
	uint32_t timeUs;
} pd_rx_t;

// Check the length and the CRC of one message (D11).
// The length must be 2 + 4 x (number of data objects) + 4.
// Return MSG_CHECK_*.
uint8_t cap_check_message( const uint8_t *data, uint16_t count, bool crcCheck );

// Clear the capture entry and the analysis state.
void cap_reset( log_capture_t *c, bool crcCheck );

// Analyse one received message.
void cap_add_message( log_capture_t *c, const pd_rx_t *m );

// True when a valid Source_Capabilities (correct length and CRC) is stored.
bool cap_have_valid_caps( const log_capture_t *c );

// Set the status code and the header flags at the capture end.
// attached: an Rp was seen on CC1 or CC2.
void cap_finish( log_capture_t *c, bool attached );

#endif
