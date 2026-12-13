// Command line parser for the SDI terminal. No hardware access.
//
// Commands (one line each, words are not case sensitive):
//   set <V> <A>   PPS set point, for example "set 9.00 1.50"
//   5v            back to the fixed 5 V PDO 1
//   status        PDOs, contract, set point, counts, reset reason
//   caps          decoded PDO list
//   help          command list
//   limit         user limits: limit, limit on, limit off,
//                 limit <minV> <maxV> <maxA> (control panel D44)
//   preset        presets: preset, preset use <n>, preset save <n>
//                 (n = 1-10, control panel D59)
//   readback      PPS_Status readback: readback, readback on,
//                 readback off, readback check (control panel D59)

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
#define CMD_LIMIT  7
#define CMD_PRESET 8
#define CMD_READBACK 9

// CMD_LIMIT forms.
#define LIM_QUERY 0
#define LIM_ON    1
#define LIM_OFF   2
#define LIM_SET   3

// CMD_PRESET forms.
#define PRE_LIST 0
#define PRE_USE  1
#define PRE_SAVE 2

// CMD_READBACK forms.
#define RBF_QUERY 0
#define RBF_ON    1
#define RBF_OFF   2
#define RBF_CHECK 3

// Parse limits. The APDO check comes later; these only stop bad input.
#define CMD_MAX_MV 30000u
#define CMD_MAX_MA 10000u

typedef struct
{
	int kind;        // CMD_*
	uint32_t mv;     // CMD_SET: voltage in mV, not rounded
	uint32_t ma;     // CMD_SET: current in mA, not rounded
	int form;        // CMD_LIMIT: LIM_*; CMD_PRESET: PRE_*; CMD_READBACK: RBF_*
	int slot;        // CMD_PRESET, PRE_USE and PRE_SAVE: 1-10
	uint32_t minMv;  // CMD_LIMIT, LIM_SET: values, not rounded
	uint32_t maxMv;
	uint32_t maxMa;
	const char *err; // CMD_ERROR: reason
} cmd_t;

// Parse a decimal number with at most 3 decimals ("9", "9.5", "9.005")
// into thousandths. len is the number of characters. Return 0 if valid,
// -1 if not.
int cmd_parse_milli( const char *s, int len, uint32_t *out );

void cmd_parse( const char *line, cmd_t *c );

#endif
