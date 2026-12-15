// Board start-up helpers.

#ifndef BOARD_H
#define BOARD_H

#include <stdbool.h>
#include <stdint.h>

// Read RCC_RSTSCKR of this boot, then clear the flags (RMVF) for the next
// boot. Call once, after SystemInit().
uint32_t board_take_reset_flags( void );

// Service mode (control panel D10, D67): read PA5 (encoder switch) with its
// pull-up. true: PA5 stays low for 50 ms at this reset (knob pressed), so
// SDI stays on for this boot. A high pin gives false after 1 ms. Call first
// in main(), after SystemInit(); it enables the GPIOA clock itself.
bool board_service_mode( void );

// Normal mode only (control panel D11, D12): SDI off (AFIO_PCFR1 SW_CFG =
// 100) and USART3 remap 01 (TX PC18, RX PC19), in one read-modify-write.
// Then PC18 = alternate push-pull output, PC19 = input with pull-up,
// through GPIOC->CFGXR. The only AFIO_PCFR1 write in the firmware. After
// it, the WCH-LinkE cannot reach the chip until a reset with the knob
// pressed (PA5).
void board_debug_pins_to_uart( void );

#endif
