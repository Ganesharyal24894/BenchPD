// Settings record in flash: user limits, presets and the readback switch
// (control panel D40, D41, D42, D50).
//
// Two pages (A and B) with a sequence number: each save goes to the page
// that does not hold the newest record, so a power loss during a save
// keeps the old record. A save writes only when the values change, and
// only from settings_step() in the main loop when pe_flash_ok() is true:
// the erase in one pass, the program and the read-back in a later pass.
// One snapshot in RAM holds all values; each setter copies it, changes its
// part and calls settings_save(). Main loop context only.

#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

#include "lib/flash_port.h"
#include "pd/pps_limits.h"

#define SET_LOAD_OK    0 // a valid v2 record
#define SET_LOAD_BLANK 1 // both pages blank: no saved data
#define SET_LOAD_BAD   2 // no valid record
#define SET_LOAD_V1    3 // a v1 record (step 4c): limits only

#define SET_SAVED   0
#define SET_PENDING 1
#define SET_FAILED  2 // read-back differs; the next save tries again

// Record layout (little-endian, at the page start). v2 (D50): 64 bytes,
// CRC over bytes 0-59. v1 (D40): 24 bytes, CRC over bytes 0-19.
#define SET_MAGIC           0x54455350u // "PSET"
#define SET_VERSION         2u
#define SET_VERSION_V1      1u
#define SET_RECORD_BYTES    64u
#define SET_RECORD_V1_BYTES 24u

// Presets (D51): 10 slots; mv = 0 and ma = 0 is an empty slot.
#define PRESET_N 10
typedef struct
{
	uint16_t mv;
	uint16_t ma;
} preset_t;

typedef struct
{
	pps_user_t lim;
	preset_t pre[PRESET_N];
	bool rbShow; // readback "Show on home" (D56)
} settings_t;

// port NULL: no flash (the host tests without a fake): loads give the
// defaults and saves stay pending. The snapshot gets the defaults.
void settings_init( const flash_port_t *port );

// The values of the newest valid record (v1 or v2) into s and into the
// snapshot. The limits are clamped into the bounds of this build; a preset
// that is not valid loads as empty. v1: the preset defaults and readback
// off. Blank or not valid: limits off with the defaults (LIM_V_LO,
// LIM_V_HI, LIM_I_HI), the preset defaults, readback off. No write.
int settings_load( settings_t *s );

// The snapshot becomes s; a save is due unless s equals the newest record.
void settings_save( const settings_t *s );

// The snapshot: the values in use now.
const settings_t *settings_now( void );

// One flash step when one is due and pe_flash_ok() is true.
void settings_step( uint32_t now );

// SET_SAVED, SET_PENDING or SET_FAILED, and its name for the shell.
int settings_state( void );
const char *settings_state_name( void );

#endif
