// User limits record in flash (control panel D40, D41, D42).
//
// Two pages (A and B) with a sequence number: each save goes to the page
// that does not hold the newest record, so a power loss during a save
// keeps the old record. A save writes only when the values change, and
// only from settings_step() in the main loop when pe_flash_ok() is true:
// the erase in one pass, the program and the read-back in a later pass.
// Main loop context only.

#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdint.h>

#include "lib/flash_port.h"
#include "pd/pps_limits.h"

#define SET_LOAD_OK    0 // a valid record
#define SET_LOAD_BLANK 1 // both pages blank: no saved data
#define SET_LOAD_BAD   2 // no valid record

#define SET_SAVED   0
#define SET_PENDING 1
#define SET_FAILED  2 // read-back differs; the next save tries again

// Record layout (little-endian, 24 bytes at the page start).
#define SET_MAGIC   0x54455350u // "PSET"
#define SET_VERSION 1u
#define SET_RECORD_BYTES 24u

// port NULL: no flash (the host tests without a fake): loads give the
// defaults and saves stay pending.
void settings_init( const flash_port_t *port );

// The limits of the newest valid record, clamped into the bounds of this
// build; else off with the defaults (LIM_V_LO, LIM_V_HI, LIM_I_HI).
int settings_load( pps_user_t *u );

// Ask for a save of u; nothing to do when u equals the newest record.
void settings_save( const pps_user_t *u );

// One flash step when one is due and pe_flash_ok() is true.
void settings_step( uint32_t now );

// SET_SAVED, SET_PENDING or SET_FAILED, and its name for the shell.
int settings_state( void );
const char *settings_state_name( void );

#endif
