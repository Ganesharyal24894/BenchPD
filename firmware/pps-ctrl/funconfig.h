#ifndef _FUNCONFIG_H
#define _FUNCONFIG_H

// pps-ctrl configuration. Based on firmware/pd-detect/funconfig.h
// (decision D19 of notes/pd-detect/decisions.md).
// The board has VDD = 3.3 V, so FUNCONF_USE_5V_VDD stays at its default 0.

// No ch32fun print back end. All text goes through out.c and sdi.c, which
// never wait. With these values ch32fun defines no _write() and no
// putchar(), so a call to printf() or puts() stops the link.
#define FUNCONF_USE_DEBUGPRINTF     0
#define FUNCONF_USE_UARTPRINTF      0
#define FUNCONF_USE_USBPRINTF       0

// No hard-fault print. With 1, the fault handler waits for a debugger with
// no time limit (ch32fun.h comment, item 8d).
#define FUNCONF_DEBUG_HARDFAULT     0

// No hardware interrupt stack. INTERRUPT_DECORATOR is then the plain
// "interrupt" attribute (plan.md F11).
#define FUNCONF_ENABLE_HPE          0

// SysTick counts at HCLK = 48 MHz. pd_phy.c uses it for all times.
#define FUNCONF_SYSTICK_USE_HCLK    1
#define FUNCONF_USE_HSI             1

#endif
