// Command line parser for the SDI terminal. No hardware access.
//
// Commands (one line each, words are not case sensitive):
//   set <V> <A>   PPS set point, for example "set 9.00 1.50"
//   5v            back to the fixed 5 V PDO 1
//   status        PDOs, contract, set point, counts, reset reason
//   caps          decoded PDO list
//   help          command list

#ifndef CMD_H
#define CMD_H

#include <stdint.h>

#define CMD_NONE   0 // empty line
#define CMD_SET    1
#define CMD_5V     2
#define CMD_STATUS 3
#define CMD_CAPS   4
#define CMD_HELP   5
#define CMD_ERROR  6

// Parse limits. The APDO check comes later; these only stop bad input.
#define CMD_MAX_MV 30000u
#define CMD_MAX_MA 10000u

typedef struct
{
	int kind;        // CMD_*
	uint32_t mv;     // CMD_SET: voltage in mV, not rounded
	uint32_t ma;     // CMD_SET: current in mA, not rounded
	const char *err; // CMD_ERROR: reason
} cmd_t;

// Parse a decimal number with at most 3 decimals ("9", "9.5", "9.005")
// into thousandths. len is the number of characters. Return 0 if valid,
// -1 if not.
int cmd_parse_milli( const char *s, int len, uint32_t *out );

void cmd_parse( const char *line, cmd_t *c );

#endif
