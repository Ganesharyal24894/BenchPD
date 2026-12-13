// USB PD message building and decoding for the PPS sink.
//
// This module has no hardware access. The host tests use it directly.
// All field positions come from the USB PD specification R3.2 V1.2
// ("PD32", see notes/pd-detect/plan.md, section Sources). The code uses
// explicit shifts and masks, not bit-fields.

#ifndef PD_MSG_H
#define PD_MSG_H

#include <stdbool.h>
#include <stdint.h>

// Message header fields (PD32 Table 6.2).
#define PD_HDR_TYPE( h )  ( (uint8_t)( ( h ) & 0x1Fu ) )         // bits 4:0
#define PD_HDR_DROLE( h ) ( (uint8_t)( ( ( h ) >> 5 ) & 1u ) )   // bit 5
#define PD_HDR_REV( h )   ( (uint8_t)( ( ( h ) >> 6 ) & 3u ) )   // bits 7:6
#define PD_HDR_PROLE( h ) ( (uint8_t)( ( ( h ) >> 8 ) & 1u ) )   // bit 8
#define PD_HDR_MSGID( h ) ( (uint8_t)( ( ( h ) >> 9 ) & 7u ) )   // bits 11:9
#define PD_HDR_NDO( h )   ( (uint8_t)( ( ( h ) >> 12 ) & 7u ) )  // bits 14:12
#define PD_HDR_EXT( h )   ( (uint8_t)( ( ( h ) >> 15 ) & 1u ) )  // bit 15

// Specification Revision field values (PD32 Table 6.2).
#define PD_REV_10 0u // deprecated, the receiver reads it as Revision 2.0
#define PD_REV_20 1u
#define PD_REV_30 2u // "Revision 3.x"

// Control Message types (PD32 Table 6.4).
#define PD_CTRL_GOODCRC             0x01u
#define PD_CTRL_GOTOMIN             0x02u
#define PD_CTRL_ACCEPT              0x03u
#define PD_CTRL_REJECT              0x04u
#define PD_CTRL_PING                0x05u
#define PD_CTRL_PS_RDY              0x06u
#define PD_CTRL_GET_SOURCE_CAP      0x07u
#define PD_CTRL_GET_SINK_CAP        0x08u
#define PD_CTRL_DR_SWAP             0x09u
#define PD_CTRL_PR_SWAP             0x0Au
#define PD_CTRL_VCONN_SWAP          0x0Bu
#define PD_CTRL_WAIT                0x0Cu
#define PD_CTRL_SOFT_RESET          0x0Du
#define PD_CTRL_NOT_SUPPORTED       0x10u
#define PD_CTRL_GET_PPS_STATUS      0x14u

// Data Message types (PD32 Table 6.5).
#define PD_DATA_SOURCE_CAP     0x01u
#define PD_DATA_REQUEST        0x02u
#define PD_DATA_BIST           0x03u
#define PD_DATA_SINK_CAP       0x04u
#define PD_DATA_ALERT          0x06u
#define PD_DATA_VENDOR_DEFINED 0x0Fu

// Extended Message types (PD32 Table 6.53).
#define PD_EXT_PPS_STATUS 0x0Cu

// Maximum number of data objects in one message (PD32 Table 6.2: 3-bit
// field; section 6.1.4: 7 data objects).
#define PD_MAX_OBJ 7u

// nMessageIDCount (PD32 Table 7.11): the MessageID counter rolls over
// after 7.
#define PD_MSGID_MASK 7u

// Build the header of a message that this sink sends. Extended = 0,
// Port Power Role = 0 (Sink), Port Data Role = 0 (UFP). PD32 Table 6.2
// gives 0 for the port with Rd at attach. This firmware does no role swap.
uint16_t pd_header( uint8_t type, uint8_t ndo, uint8_t msgId, uint8_t rev );

// Build the GoodCRC header for a received message header.
// PD32 section 6.1.3: reply 01b to a message with 01b (or 00b). Reply 10b
// (Revision 3.0) to a message with 10b or 11b.
uint16_t pd_goodcrc_header( uint16_t rxHeader );

// The revision this sink uses after a Source_Capabilities message with the
// header rxHeader (PD32 section 6.1.3.1 item 2): the highest revision that
// the sink supports (3.0) that is not above the revision of the source.
uint8_t pd_sink_rev( uint16_t capsHeader );

// True if the header is a Control Message of the given type
// (PD32 section 6.3: Extended = 0 and Number of Data Objects = 0).
bool pd_is_ctrl( uint16_t h, uint8_t type );

// ------------------------------------------------------------ PDO decode

#define PDO_KIND_FIXED    0u
#define PDO_KIND_BATTERY  1u
#define PDO_KIND_VARIABLE 2u
#define PDO_KIND_PPS      3u // Augmented PDO, APDO type 00b (SPR PPS)
#define PDO_KIND_APDO     4u // other Augmented PDO (EPR AVS, SPR AVS, invalid)

typedef struct
{
	uint8_t kind;   // PDO_KIND_*
	uint16_t minMv; // fixed: the voltage; PPS: minimum voltage
	uint16_t maxMv; // fixed: the voltage; PPS: maximum voltage
	uint16_t maxMa; // fixed, variable, PPS: maximum current; else 0
} pd_pdo_info_t;

// Decode one Source PDO (PD32 Tables 6.6, 6.7, 6.8, 6.11, 6.12, 6.13).
void pd_pdo_decode( uint32_t pdo, pd_pdo_info_t *out );

// ------------------------------------------------------------ RDO build

// Request Data Object flags that this sink sets (PD32 Tables 6.19, 6.21):
// - bit 24 No USB Suspend = 1: keep the contract during USB suspend.
// - bit 25 USB Communications Capable = 0: the board has no USB data
//   connection to the charger.
// - bit 26 Capability Mismatch = 0, bit 23 Unchunked Extended Messages
//   Supported = 0, bit 22 EPR Capable = 0.
#define RDO_NO_USB_SUSPEND ( 1u << 24 )

// Fixed RDO (PD32 Table 6.19): Object Position in bits 31:28, Operating
// Current in 10 mA units in bits 19:10, Maximum Operating Current (set equal
// to the Operating Current) in bits 9:0. pos is 1..7.
uint32_t pd_rdo_fixed( uint8_t pos, uint16_t ma );

// PPS RDO (PD32 Table 6.21): Object Position in bits 31:28, Output Voltage
// in 20 mV units in bits 20:9, Operating Current in 50 mA units in
// bits 6:0. mv must be a multiple of 20 and ma a multiple of 50.
uint32_t pd_rdo_pps( uint8_t pos, uint16_t mv, uint16_t ma );

// RDO field read-back (same tables).
#define RDO_POS( r )          ( (uint8_t)( ( ( r ) >> 28 ) & 0xFu ) )
#define RDO_PPS_MV( r )       ( (uint16_t)( ( ( ( r ) >> 9 ) & 0xFFFu ) * 20u ) )
#define RDO_PPS_MA( r )       ( (uint16_t)( ( ( r ) & 0x7Fu ) * 50u ) )
#define RDO_FIXED_MA( r )     ( (uint16_t)( ( ( ( r ) >> 10 ) & 0x3FFu ) * 10u ) )

// Sink_Capabilities PDO 1 (PD32 Table 6.9): Fixed 5 V, 3.00 A operational
// current. All flags 0 (no Dual-Role, Higher Capability 0, not USB
// communications capable, no Fast Role Swap).
uint32_t pd_sink_pdo_5v( void );

// ------------------------------------------------------------ PPS_Status

// PPS Status Data Block (PD32 Table 6.58), raw fields.
typedef struct
{
	uint16_t vRaw; // Output Voltage, 20 mV units; PPS_ST_V_NONE = not supported
	uint8_t iRaw;  // Output Current, 50 mA units; PPS_ST_I_NONE = not supported
	uint8_t flags; // Real Time Flags: PTF bits 2-1, OMF bit 3
} pd_pps_status_t;

#define PPS_ST_V_NONE      0xFFFFu
#define PPS_ST_I_NONE      0xFFu
#define PPS_ST_OMF( f )    ( ( ( f ) >> 3 ) & 1u ) // 1 = Current Limit mode

// Decode a received PPS_Status message (header hdr, nobj data objects).
// The message is one chunk of a Chunked Extended Message (the sink sets
// Unchunked Extended Messages Supported = 0 in its RDO). The objects hold
// the bytes in order: obj[0] bits 15-0 = Extended Message Header (PD32
// Table 6.50), bits 31-16 = PPSSDB bytes 0-1; obj[1] bits 15-0 = PPSSDB
// bytes 2-3, bits 31-16 = pad. Return true only for Extended = 1, type
// PPS_Status, 2 objects or more, Chunked = 1, Chunk Number 0, Request
// Chunk 0 and Data Size 4.
bool pd_pps_status_decode( uint16_t hdr, uint8_t nobj, const uint32_t *obj, pd_pps_status_t *st );

// ------------------------------------------------------------ protocol layer

// MessageID counter and stored MessageID (PD32 sections 7.32.1-7.32.3).
typedef struct
{
	uint8_t txId; // MessageIDCounter for messages that this sink sends
	int8_t rxId;  // stored MessageID of the last received message, -1 = none
} pd_prl_t;

// Reset both values (PD32 9.1.2.3.2, 9.2.4.1, 9.1.2.2.1.3).
void prl_reset( pd_prl_t *p );

// Check a received message (not a GoodCRC) after the GoodCRC is sent.
// Return true for a new message, false for a retry that the sink must drop
// (PD32 section 7.32.3). A Soft_Reset message resets the counter and the
// stored MessageID first (PD32 9.1.2.3.2), so it is always new.
bool prl_rx_check( pd_prl_t *p, uint16_t hdr );

// Increment the MessageIDCounter after a send: after a matching GoodCRC,
// after the last retry, or when an incoming message discards the send
// (PD32 9.1.2.2.1.7, 9.1.2.2.1.9, PRL_Tx_Discard_Message).
void prl_tx_done( pd_prl_t *p );

#endif
