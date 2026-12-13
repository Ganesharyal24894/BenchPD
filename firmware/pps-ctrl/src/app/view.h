// Text of the control panel lines: contract state, set point, charger
// range, PDO rows. Text only, no state, no drawing.

#ifndef VIEW_H
#define VIEW_H

#include <stdbool.h>
#include <stdint.h>

#include "pd/pd_policy.h"
#include "pd/pps_limits.h"

#define VIEW_MAX 19 // characters of the longest text ("4.0-11.0V max 3.00A")
#define VIEW_COL 9  // characters of the right column, (128 - 74) / 6

// Contract state, 3 lines. st: status word, "PPS OK" ("PPS" while a
// Request is pending), "5V fixed", "waiting" (no contract yet) or
// "REFUSED" (lastUserResult is PE_REQ_REFUSED or PE_REQ_REV20). cv and ci:
// voltage and current of the active contract, for example "9.00V" and
// "1.50A"; "" with no contract.
void view_contract( const pe_t *pe, int lastUserResult, char st[VIEW_MAX + 1], char cv[VIEW_MAX + 1],
	char ci[VIEW_MAX + 1] );

// "9.00V" and "1.50A" (the third decimal is cut off).
void view_volts( uint16_t mv, char out[VIEW_MAX + 1] );
void view_amps( uint16_t ma, char out[VIEW_MAX + 1] );

// Charger range, 2 lines: "3.3-11.0V" / "max 3.00A" (minimum rounded up,
// maximum down, to 0.1 V). With no PPS APDO: "no PPS" / "".
void view_range( const pps_range_t *r, char l1[VIEW_MAX + 1], char l2[VIEW_MAX + 1] );

// The range on one line (Set V/I): "4.0-11.0V max 3.00A" or "no PPS".
void view_range_line( const pps_range_t *r, char out[VIEW_MAX + 1] );

// The charger PPS range with no floor and no limits (the Limits screen
// reference, D39): "PPS 3.3-11.0V 3.00A" or "no PPS".
void view_charger_line( const uint32_t *pdo, uint8_t n, char out[VIEW_MAX + 1] );

// One Source PDO: "F 9.00V 3.00A", "P3.3-11.0V 2.75A", "V5.0-12.0V 3.00A",
// "B5.0-12.0V" or "APDO".
void view_pdo( uint32_t pdo, char out[VIEW_MAX + 1] );

// Preset text (D51): "5.00V 1.00A", with " n/a" when na; "--" for an
// empty slot (mv 0).
void view_preset( uint16_t mv, uint16_t ma, bool na, char out[VIEW_MAX + 1] );

// The value that Save stores (D51): "now 9.00V 1.50A".
void view_now( uint16_t mv, uint16_t ma, char out[VIEW_MAX + 1] );

// Readback check result lines (D55) for a CTL_RB_* result; st and clSeen
// for CTL_RB_DATA. Return the number of lines (1-3).
uint8_t view_check( int result, const pd_pps_status_t *st, bool clSeen, char out[3][VIEW_MAX + 1] );

#endif
