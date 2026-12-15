// Control panel: home screen with a menu, Set V/I, Limits, Scan charger,
// Presets and Readback. It draws into a framebuffer and makes its requests only
// through ctl.
//
// The main loop gives the time. No hardware access. Main loop context
// only.

#ifndef PANEL_H
#define PANEL_H

#include <stdbool.h>
#include <stdint.h>

#include "app/keys.h"
#include "lib/gfx.h"

// Steps of Set V/I and Limits, and the save time (control panel D33).
#define PANEL_STEP_MV 100u
#define PANEL_STEP_MA 50u
#define PANEL_SAVE_MS 2000u // an edit is saved this long after the last turn
#define PANEL_RESCAN_MS 3000u // Scan charger: scan again this long after an answer
#define PANEL_DIM_MS 60000u   // dim after this long with no key activity (D57)
#define PANEL_ROW_MS 5000u    // home: the menu row hides after this long (D58)
#define PANEL_TURN_GAP_MS 250u // a dropped turn ends after this long with no click (D64)

// Call after ctl_init().
void panel_init( uint32_t now );

// One event of the encoder (keys_step()).
void panel_key( const key_ev_t *ev, uint32_t now );

// Edit save, scan result, then draw the screen. The screen is drawn
// again only when its model changes; only changed chunks get dirty.
void panel_step( uint32_t now );

// True while the display is dimmed (D57). main.c gives it to the display
// driver each pass.
bool panel_dim( void );

// The front buffer for the display driver.
gfx_t *panel_gfx( void );

#endif
