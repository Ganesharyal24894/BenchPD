// Raw read of the two buttons: fwd/top = PA5, back/down = PA0. Inputs
// with the internal pull-up; a pressed button pulls the pin low.

#ifndef BUTTONS_H
#define BUTTONS_H

#include <stdint.h>

#define BTN_FWD  0x01u // PA5 (KEYS_RAW_FWD)
#define BTN_BACK 0x02u // PA0 (KEYS_RAW_BACK)

void buttons_init( void );   // GPIOA clock on, inputs with pull-up
uint8_t buttons_raw( void ); // 1 = pressed (pin low)

#endif
