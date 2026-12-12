// Fast page erase and program. See flash_fast.h.
//
// Steps from RM section 20.4.5 (program) and 20.4.6 (erase): the FTPG or FTER
// bit stays set for all steps of one operation, as in the RM and in ch32fun
// examples/flashtest/flashtest.c. WCH EVT ch32x035_flash.c sets and clears
// FTPG around each step; the key, bit and address values are the same.
// The code waits for BSY = 0. Like EVT, it does not write FLASH_STATR to clear
// EOP: a write to FLASH_STATR also writes the BOOT_MODE and BOOT_LOCK bits.
// Each wait has a time limit, so that a flash fault cannot stop the firmware
// before USB starts. After a timeout the read-back compare of the caller
// finds the error.

#include "ch32fun.h"
#include "flash_fast.h"

// Longest wait for one flash step. A page erase takes at most 3.0 ms and a
// page program at most 2.0 ms (DS Table 3-11).
#define FLASH_WAIT_LIMIT_TICKS ( FUNCONF_SYSTEM_CORE_CLOCK / 1000u * 20u ) // 20 ms

// Wait until BSY = 0. SysTick counts also while the CPU stalls.
// Return 0, or -1 at the time limit.
static int wait_not_busy( void )
{
	uint32_t start = SysTick->CNTL;
	while ( FLASH->STATR & FLASH_STATR_BSY )
	{
		if ( SysTick->CNTL - start > FLASH_WAIT_LIMIT_TICKS )
			return -1;
	}
	return 0;
}

// Unlock the flash controller and the fast mode. The key writes must come one
// after the other with no other access between them (RM 20.4.2), so the
// interrupts are off during the key writes only (D23). A key write when the
// lock is already open can be an error, so each step checks its lock bit.
static void unlock( void )
{
	__disable_irq();
	if ( FLASH->CTLR & FLASH_CTLR_LOCK )
	{
		FLASH->KEYR = FLASH_KEY1;
		FLASH->KEYR = FLASH_KEY2;
	}
	if ( FLASH->CTLR & FLASH_CTLR_FLOCK )
	{
		FLASH->MODEKEYR = FLASH_KEY1;
		FLASH->MODEKEYR = FLASH_KEY2;
	}
	__enable_irq();
}

// Lock the fast mode and the flash controller again.
static void lock( void )
{
	FLASH->CTLR |= FLASH_CTLR_FLOCK;
	FLASH->CTLR |= FLASH_CTLR_LOCK;
}

void flash_erase_page( uint32_t addr )
{
	unlock();
	if ( wait_not_busy() == 0 )
	{
		FLASH->CTLR |= FLASH_CTLR_FTER;
		FLASH->ADDR = addr;
		FLASH->CTLR |= FLASH_CTLR_STRT;
		wait_not_busy();
		FLASH->CTLR &= ~FLASH_CTLR_FTER;
	}
	lock();
}

void flash_program_page( uint32_t addr, const uint32_t *words )
{
	unlock();
	if ( wait_not_busy() != 0 )
	{
		lock();
		return;
	}

	// Clear the 256-byte buffer.
	FLASH->CTLR |= FLASH_CTLR_FTPG;
	FLASH->CTLR |= FLASH_CTLR_BUFRST;
	int err = wait_not_busy();

	// Load 64 words, at consecutive addresses.
	for ( int i = 0; i < 64 && !err; i++ )
	{
		*(volatile uint32_t *)( addr + 4u * i ) = words[i];
		FLASH->CTLR |= FLASH_CTLR_BUFLOAD;
		err = wait_not_busy();
	}

	// Program the page.
	if ( !err )
	{
		FLASH->ADDR = addr;
		FLASH->CTLR |= FLASH_CTLR_STRT;
		wait_not_busy();
	}
	FLASH->CTLR &= ~FLASH_CTLR_FTPG;
	lock();
}
