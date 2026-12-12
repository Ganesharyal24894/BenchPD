// Text output of the records (decisions D12, D20).
//
// Flash holds only raw data. These functions decode it when they print.
// Each line starts with an uppercase tag. The caller starts and ends the
// reply (cdc_reply_begin(), cdc_reply_end()).

#ifndef REPORT_H
#define REPORT_H

#include <stdint.h>

#include "log_format.h"

// Print " NAME" for each reset flag that is set (F7).
void report_reset_flags( uint32_t flags );

// Print one capture entry (all lines of the capture part of a record).
void report_capture( const log_capture_t *c );

// Print all records, then "LOG FULL" if the log is full, then the line
// "END <records> <entries> <free pages>".
void report_dump( void );

const char *report_status_name( uint8_t status );

#endif
