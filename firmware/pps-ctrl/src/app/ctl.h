// Control API: the user requests to the policy engine. The shell (SDI or
// UART) and the control panel use the same rounding and limits. No text output here.
//
// Main loop context only.

#ifndef CTL_H
#define CTL_H

#include <stdint.h>

#include <stdbool.h>

#include "app/settings.h"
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

// One scan-list row (0 .. npdo-1): pe_request_row(). Return r->result.
int ctl_set_row( uint8_t index, ctl_set_t *r );

// User limits (control panel D36): pe_set_user_limits(), then a save of
// the snapshot with the new limits (settings_save(); the flash write comes
// later, D42).
void ctl_set_limits( const pps_user_t *u );
// The same at boot, from the saved record: no save.
void ctl_load_limits( const pps_user_t *u );
// The user limits now in force.
const pps_user_t *ctl_user_limits( void );

// Scan: pe_request_src_caps(). Return PE_REQ_OK, PE_REQ_BUSY or
// PE_REQ_NO_CAPS. The result shows in ctl_pe()->srcCapResult.
int ctl_scan( void );

// ------------------------------------------------------------ presets (D51-D53)

// ctl_preset_use() result for an empty slot (not a PE_REQ_* value).
#define CTL_PRESET_EMPTY 20

// Slot k (0..PRESET_N-1) of the snapshot.
const preset_t *ctl_preset( uint8_t k );

// Request slot k: ctl_set_pps() with the slot values (the same checks as
// "set"; no clamp). Empty slot: CTL_PRESET_EMPTY, no request. Return
// r->result.
int ctl_preset_use( uint8_t k, ctl_set_t *r );

// The value that a preset save stores now (D51): a PPS target gives its mv
// and ma; the fixed 5 V target gives 5.00 V / 1.00 A (D2). Return true for
// a PPS target.
bool ctl_save_value( uint16_t *mv, uint16_t *ma );

// Store the present target in slot k: a PPS target gives its mv and ma;
// the fixed 5 V target gives 5.00 V / 1.00 A (D2). Then a save. Return
// true for a PPS target.
bool ctl_preset_save( uint8_t k );

// D53: slot k is not empty and a recall now would be refused (no caps,
// rev 2.0, no usable APDO, outside the effective range or above its
// current). The same check as ctl_preset_use() (pe_check_pps()).
bool ctl_preset_na( uint8_t k );

// ------------------------------------------------------------ readback (D54-D56)

// One PPS status check: pe_request_pps_status(). PE_REQ_NOT_PPS is kept
// as the result "no PPS contract" until the next check starts.
int ctl_readback_check( void );

// Result of the last check of this boot (D55), for the panel and the shell.
#define CTL_RB_NOT_CHECKED 0
#define CTL_RB_CHECKING    1
#define CTL_RB_NO_PPS      2
#define CTL_RB_DATA        3 // see ctl_pe()->ppsSt, ppsStClSeen
#define CTL_RB_TIMEOUT     4
#define CTL_RB_NOT_SUP     5
int ctl_readback_result( void );

// "Show on home" (saved). ctl_set_readback_show() saves the switch only.
bool ctl_readback_show( void );
void ctl_set_readback_show( bool on );

// Measured values of the last PPS_Status data of this boot when they are
// fresh: V and I both given, the same contract (ppsStRdo = active.rdo) and
// at most CTL_RB_FRESH_MS old; an open check does not end them. Return
// false else.
#define CTL_RB_FRESH_MS 3000u
bool ctl_readback_fresh( uint32_t now, uint32_t *mv, uint16_t *ma, bool *cl );

// The same age and contract rules. One present field is enough. *vOk is
// true when *mv is written; *iOk when *ma is written. Return false when
// neither field is present. *cl is the OMF bit (current limit).
bool ctl_readback_meas( uint32_t now, uint32_t *mv, bool *vOk, uint16_t *ma, bool *iOk, bool *cl );

// A user check (panel Check, the switch turned on, shell "readback on" or
// "readback check"): the count goes up; the panel starts a stopped home
// poll again on a change (D56).
void ctl_readback_user( void );
uint8_t ctl_readback_user_count( void );

// Read-only state for the report text and a later display.
const pe_t *ctl_pe( void );

// Reset flags of this boot, as given to ctl_init().
uint32_t ctl_reset_flags( void );

#endif
