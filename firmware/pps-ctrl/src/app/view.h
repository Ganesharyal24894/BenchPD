// Text of the control panel lines: contract state, set point, charger
// range, PDO rows. Text only, no state, no drawing.

#ifndef VIEW_H
#define VIEW_H

#include <stdint.h>

#include "pd/pd_policy.h"
#include "pd/pps_limits.h"

#define VIEW_MAX 16 // characters in one line at scale 1 (128 / 8)

// Contract state: "PPS 9.00V OK" (" OK" only with no Request pending),
// "5V fixed", "waiting" (no contract yet) or "REFUSED" (lastUserResult is
// PE_REQ_REFUSED or PE_REQ_REV20).
void view_contract( const pe_t *pe, int lastUserResult, char out[VIEW_MAX + 1] );

// "9.00V" and "1.50A" (the third decimal is cut off).
void view_volts( uint16_t mv, char out[VIEW_MAX + 1] );
void view_amps( uint16_t ma, char out[VIEW_MAX + 1] );

// "3.3-11.0V 3.00A" (minimum rounded up, maximum down, to 0.1 V), or
// "no PPS".
void view_range( const pps_range_t *r, char out[VIEW_MAX + 1] );

// One Source PDO: "F 9.00V 3.00A", "P3.3-11.0V 2.75A", "V5.0-12.0V 3.00A",
// "B5.0-12.0V" or "APDO".
void view_pdo( uint32_t pdo, char out[VIEW_MAX + 1] );

#endif
