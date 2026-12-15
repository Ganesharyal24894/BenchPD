// Rotary encoder with a push switch: A = PA0 (TIM2_CH1), B = PA1
// (TIM2_CH2), switch = PA5 to GND, common = GND. TIM2 counts the edges of
// A and B in hardware, so no edge is lost while the main loop is busy.
// All three pins use the internal pull-up.

#ifndef ENCODER_H
#define ENCODER_H

#include <stdbool.h>
#include <stdint.h>

// GPIOA and TIM2 clocks on, pull-ups on, TIM2 in encoder mode (about 1 ms).
// The counter gets the phase of A and B. Call before keys_init().
void encoder_init( void );

// Raw counter: 16 bits, it wraps at both ends. One count per edge of A or
// B. The count modulo 4 is the phase: 0 = A and B low, 1 = only A high, 2 =
// both high, 3 = only B high. So it is even where A = B.
uint16_t encoder_count( void );

// Raw switch level: true = pressed (pin low).
bool encoder_down( void );

#endif
