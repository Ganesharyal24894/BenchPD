// Control panel: home screen with a menu, Set V/I, Limits and Scan
// charger. It draws into a framebuffer and makes its requests only
// through ctl.
//
// The main loop gives the time. No hardware access. Main loop context
// only.

#ifndef PANEL_H
#define PANEL_H

#include <stdint.h>

#include "app/keys.h"
#include "lib/gfx.h"

// Steps of Set V/I and Limits, and the save time (control panel D33).
#define PANEL_STEP_MV 100u
#define PANEL_STEP_MA 50u
#define PANEL_SAVE_MS 2000u // an edit is saved this long after the last key event
#define PANEL_RESCAN_MS 3000u // Scan charger: scan again this long after an answer

// Call after ctl_init().
void panel_init( uint32_t now );

// One key event (keys_step()).
void panel_key( const key_ev_t *ev, uint32_t now );

// 1 s commit, scan result, then draw the screen. The screen is drawn
// again only when its model changes; only changed chunks get dirty.
void panel_step( uint32_t now );

// The front buffer for the display driver.
gfx_t *panel_gfx( void );

#endif
