// Control API: the user requests to the policy engine. The SDI console
// uses it now; later front-ends (buttons, a UART console) use the same
// rounding and limits. No text output here.
//
// Main loop context only.

#ifndef CTL_H
#define CTL_H

#include <stdint.h>

#include "pd/pd_policy.h"
#include "pd/pps_limits.h"

typedef struct
{
	int result;   // PE_REQ_*
	uint16_t mv;  // rounded voltage (pd_round_step, 20 mV)
	uint16_t ma;  // rounded current (pd_round_step, 50 mA)
	pd_sel_t sel; // APDO choice result (PE_REQ_REFUSED: why)
} ctl_set_t;

// resetFlags: RCC_RSTSCKR at boot (RM section 3.4.8, plan.md F7).
void ctl_init( pe_t *pe, uint32_t resetFlags );

// Round to the PPS steps, then pe_request_pps(). Return r->result.
int ctl_set_pps( uint32_t mvIn, uint32_t maIn, ctl_set_t *r );

// pe_request_5v(). Return PE_REQ_*.
int ctl_set_5v( void );

// User limits (control panel D36): pe_set_user_limits(), then a save
// (settings_save(); the flash write comes later, D42).
void ctl_set_limits( const pps_user_t *u );
// The same at boot, from the saved record: no save.
void ctl_load_limits( const pps_user_t *u );
// The user limits now in force.
const pps_user_t *ctl_user_limits( void );

// Scan: pe_request_src_caps(). Return PE_REQ_OK, PE_REQ_BUSY or
// PE_REQ_NO_CAPS. The result shows in ctl_pe()->srcCapResult.
int ctl_scan( void );

// Read-only state for the report text and a later display.
const pe_t *ctl_pe( void );

// Reset flags of this boot, as given to ctl_init().
uint32_t ctl_reset_flags( void );

#endif
