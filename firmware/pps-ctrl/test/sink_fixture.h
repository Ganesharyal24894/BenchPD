// Host test fixture for the sink policy engine: the engine state, the
// PHY stub helpers and the output ring as a string.

#ifndef SINK_FIXTURE_H
#define SINK_FIXTURE_H

#include <stdint.h>

#include "../pd_policy.h"
#include "fakes/stub_phy.h"

extern pe_t s_pe;

// One policy engine step at the stub time.
void step( void );
// The last message that the sink sent, or 0.
const stub_tx_t *last_tx( void );
// Queue a Source_Capabilities message with n PDOs.
void give_caps( const uint32_t *pdo, uint8_t n, uint16_t hdr );
// Attach, Source_Capabilities, 5 V request, Accept, PS_RDY.
void bring_up( void );
// Make the source answer the last Request with Accept and PS_RDY.
void accept_and_ready( void );
// Output ring as a string (drains the ring).
const char *take_text( void );

#endif
