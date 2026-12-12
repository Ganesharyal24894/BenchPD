// PD PHY and protocol layer of the sink (hardware part).
//
// pd_phy.c is the only code that touches the USBPD peripheral. The policy
// engine (pd_policy.c) uses only the functions below. The host tests
// replace them with test/stub_phy.c.
//
// Division of work:
// - Interrupt handler: receive, CRC check, GoodCRC within tTransmit,
//   duplicate check, message queue, Hard Reset detection. No print.
// - phy_tx(): called from the main loop. It masks the PD interrupt, sends
//   the message, waits for the GoodCRC and does the retries.

#ifndef PD_PHY_H
#define PD_PHY_H

#include <stdbool.h>
#include <stdint.h>

#include "pd/pd_msg.h"

typedef struct
{
	uint16_t header;
	uint8_t nobj;
	uint32_t obj[PD_MAX_OBJ];
} pd_msg_t;

#define PHY_TX_OK        0 // GoodCRC with the correct MessageID received
#define PHY_TX_FAIL      1 // no GoodCRC after nRetryCount retries
#define PHY_TX_DISCARDED 2 // a message came in first; the send is dropped (PD32 Table 7.3)

// Rp class at attach (Type-C R2.5 Table 4-36, comparator levels in RM
// section 21.2.15).
#define RP_NONE    0
#define RP_DEFAULT 1
#define RP_1A5     2
#define RP_3A0     3

typedef struct
{
	uint32_t rxMsgs;    // new messages passed to the policy engine
	uint32_t rxDups;    // retries dropped (PD32 7.32.3)
	uint32_t crcErrs;   // packets with a bad CRC (no GoodCRC sent)
	uint32_t lenErrs;   // packets with a bad length
	uint32_t overruns;  // queue full, message lost after its GoodCRC
	uint32_t txTimeouts; // the PHY did not end a transmit in time
	uint32_t bufErrs;   // BUF_ERR flags
	uint8_t ccLine;     // 0 none, 1 CC1, 2 CC2
	uint8_t rpClass;    // RP_*
} phy_stats_t;

// Milliseconds since boot. Call only from the main loop (not from an
// interrupt). The value rolls over after 49 days; compare with
// (uint32_t)(a - b).
uint32_t phy_now_ms( void );

// Start the PD peripheral (receive mode, no interrupt yet).
void phy_init( void );

// Attach detection. Call each main loop. Return true after the attach.
bool phy_poll_attach( uint32_t nowMs );

// Take the next received message. Return false if the queue is empty.
bool phy_rx_pop( pd_msg_t *m );

// Remove all queued messages.
void phy_rx_flush( void );

// Number of Hard Reset signals received since the last call.
uint8_t phy_take_hard_resets( void );

// Send one SOP message and wait for its GoodCRC. rev goes into the header.
// For Soft_Reset the MessageID counter and the stored MessageID are reset
// first (PD32 9.1.2.2.1.3). Return PHY_TX_*.
int phy_tx( uint8_t type, uint8_t nobj, const uint32_t *obj, uint8_t rev );

// Send Hard Reset signaling and reset the protocol layer (PD32 9.2.4.8,
// 9.1.2.4).
void phy_tx_hard_reset( void );

// PD 3.0 collision avoidance (PD32 7.31.13.1): true if Rp is SinkTxOK
// (the 3.0 A level). Call only before the sink starts an AMS.
bool phy_sink_tx_ok( void );

void phy_get_stats( phy_stats_t *s );

#endif
