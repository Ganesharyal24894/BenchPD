// Listen-only PD capture (plan section S5; decisions D3, D7-D11).
//
// The firmware never sends a PD message: no GoodCRC, no Request, nothing.
// The PHY stays in receive mode. The source therefore retries each message
// and sends no Hard Reset (F1.2).

#ifndef PD_LISTEN_H
#define PD_LISTEN_H

#include <stdbool.h>
#include <stdint.h>

#include "log_format.h"

// End of the capture (D8).
#define PD_CAPTURE_AFTER_CAPS_US 50000u   // 50 ms after the first valid Source_Capabilities
#define PD_CAPTURE_MAX_US        3000000u // 3 s after boot if no valid Source_Capabilities

// Attach detection (D9).
#define PD_ATTACH_POLL_US   1000u // time between two attach polls
#define PD_ATTACH_DEBOUNCE  5u    // polls in a row with the same result
#define PD_RP_SAMPLES       32u   // samples of the Rp class

// Microseconds from boot. t0 is the SysTick count at boot.
void pd_time_init( uint32_t t0 );
uint32_t pd_time_us( void );

// Start the PD receiver hardware and the attach detection.
// crcCheck: false only for the CRC_CHECK=0 build.
void pd_listen_start( log_capture_t *c, bool crcCheck );

// Do the next capture step. Call it in the main loop.
// Return true when the capture has ended. Then the PD interrupt is off and
// c holds the complete capture entry data.
bool pd_listen_poll( log_capture_t *c );

#endif
