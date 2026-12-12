// Host test only: PHY stub controls and records.

#ifndef STUB_PHY_H
#define STUB_PHY_H

#include <stdbool.h>
#include <stdint.h>

#include "../../pd_phy.h"

#define STUB_MAX_TX 64

typedef struct
{
	uint16_t header; // header as the PHY would send it (pd_header)
	uint8_t nobj;
	uint32_t obj[PD_MAX_OBJ];
	bool hardReset;
} stub_tx_t;

extern uint32_t stub_now;
extern bool stub_attached;
extern bool stub_txOk;     // phy_sink_tx_ok() result
extern int stub_txOkCalls; // number of phy_sink_tx_ok() calls
extern int stub_txResult;  // phy_tx() result
extern stub_tx_t stub_tx[STUB_MAX_TX];
extern int stub_ntx;
extern uint8_t stub_hardResets;
extern pd_prl_t stub_prl;

void stub_reset( void );
// Queue a received message (the PHY has sent GoodCRC and done the
// MessageID check).
void stub_rx( uint16_t header, uint8_t nobj, const uint32_t *obj );
// Queue a control message from the source with the next source MessageID.
void stub_rx_ctrl( uint8_t type );

#endif
