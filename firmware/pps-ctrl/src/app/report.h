// Caps and status text for the terminal. It reads the PD state through
// ctl_pe().
//
// Main loop context only. The functions print into the output ring
// (out.h) and do not wait.

#ifndef REPORT_H
#define REPORT_H

// The decoded PDO list of the last Source_Capabilities.
void report_caps( void );

// Firmware, state, reset reason, CC line, PDOs, contract, set point and
// counts.
void report_status( void );

#endif
