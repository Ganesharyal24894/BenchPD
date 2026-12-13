// PPS set-point limits of this firmware: rounding to the PPS steps, the
// voltage floor and the APDO choice.
//
// This module has no hardware access. The host tests use it directly.

#ifndef PPS_LIMITS_H
#define PPS_LIMITS_H

#include <stdbool.h>
#include <stdint.h>

// Limits of this firmware (notes/pps-control/requirements.md, Limits).
#define PPS_STEP_MV 20u   // PD32 Table 6.21: 20 mV units
#define PPS_STEP_MA 50u   // PD32 Table 6.21: 50 mA units
#define PPS_MIN_MA  1000u // iPpsCLMin, requirements.md

// Voltage floor for a PPS set point, in mV. The lowest allowed voltage is
// the higher of this value and the APDO minimum voltage.
// Default 0: the floor is the APDO minimum (requirements.md, Limits).
// With SB1 open, research.md P4 gives 4.0 V as the safe minimum at the
// board. To use it, build with "make PPS_V_FLOOR_MV=4000".
#ifndef PPS_V_FLOOR_MV
#define PPS_V_FLOOR_MV 0u
#endif

// The lowest set point voltage for an APDO with the minimum apdoMinMv.
static inline uint16_t pd_pps_low_mv( uint16_t apdoMinMv )
{
	return apdoMinMv > PPS_V_FLOOR_MV ? apdoMinMv : (uint16_t)PPS_V_FLOOR_MV;
}

#define SEL_OK        0
#define SEL_NO_PPS    1 // the source offers no PPS APDO
#define SEL_I_LOW     2 // current below PPS_MIN_MA
#define SEL_V_RANGE   3 // no PPS APDO covers the voltage
#define SEL_I_HIGH    4 // the APDOs that cover the voltage have less current
#define SEL_BAD_STEP  5 // mv or ma is not on the 20 mV / 50 mA step

typedef struct
{
	int result;     // SEL_*
	uint8_t pos;    // object position 1..7 (SEL_OK only)
	uint16_t limit; // SEL_I_HIGH: the highest current (mA) at this voltage
} pd_sel_t;

// Find a PPS APDO for mv and ma. mv and ma must already be rounded.
// If more than one APDO covers the set point, use the one with the lowest
// maximum voltage. If two have the same maximum voltage, use the first.
void pd_select_apdo( const uint32_t *pdo, uint8_t n, uint16_t mv, uint16_t ma, pd_sel_t *sel );

// PPS range of the charger, for a set-point editor (control panel D20).
// Only the APDOs that pd_select_apdo() can use count.
typedef struct
{
	bool any;       // at least one usable PPS APDO
	uint16_t minMv; // lowest voltage (with the floor, up to the 20 mV step)
	uint16_t maxMv; // highest voltage
	uint16_t maxMa; // highest current of all APDOs
} pps_range_t;
void pd_pps_range( const uint32_t *pdo, uint8_t n, pps_range_t *r );

// Highest current of the APDOs that cover mv; 0 if none covers it.
uint16_t pd_pps_max_ma( const uint32_t *pdo, uint8_t n, uint16_t mv );

// Round v to the nearest multiple of step. A value at the half step goes up.
uint32_t pd_round_step( uint32_t v, uint32_t step );

#endif
