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
#define PANEL_SAVE_MS 3000u // Set V/I and Limits: sent this long after the last turn
#define PANEL_RESCAN_MS 3000u // Scan charger: scan again this long after an answer
#define PANEL_DIM_MS 60000u   // dim after this long with no key activity (D57)
#define PANEL_ROW_MS 5000u    // home: the menu row hides after this long (D58)
#define PANEL_METER_MS 1000u  // home: measured digits update from this long an average
#define PANEL_TURN_GAP_MS 250u // a dropped turn ends after this long with no click (D64)
#define PANEL_SPLASH_MS 2100u // badge, from panel_init; then home or Developer Mode
#define PANEL_DEV_MS 1000u    // Developer Mode after the badge, only if the knob was held

// Home: when on, the large digits are this measured bus voltage and current.
// seq changes once per new sample. vbus_uV is microvolts. current_uA is
// microamperes and may be negative. The digits show the average of the
// samples in PANEL_METER_MS, then update. The small voltage and current
// on the right stay the set point.
void panel_meter( bool on, uint32_t seq, uint32_t vbus_uV, int32_t current_uA );

// Call after ctl_init(). knobHeld is true when the knob was held at power-up.
// That draws Developer Mode after the badge. A later force of service mode
// does not draw it.
void panel_init( uint32_t now, bool knobHeld );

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
