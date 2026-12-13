// Host tests for src/app/cmd: the command parser.
// Build and run: "make test" in firmware/pps-ctrl/.

#include <string.h>

#include "app/cmd.h"
#include "test.h"

// ---------------------------------------------------------------- parser

static void test_cmd( void )
{
	uint32_t v;
	CHECK( cmd_parse_milli( "9.00", 4, &v ) == 0 && v == 9000 );
	CHECK( cmd_parse_milli( "9", 1, &v ) == 0 && v == 9000 );
	CHECK( cmd_parse_milli( "9.5", 3, &v ) == 0 && v == 9500 );
	CHECK( cmd_parse_milli( "9.005", 5, &v ) == 0 && v == 9005 );
	CHECK( cmd_parse_milli( ".5", 2, &v ) == 0 && v == 500 );
	CHECK( cmd_parse_milli( "9.0001", 6, &v ) != 0 );
	CHECK( cmd_parse_milli( "9..0", 4, &v ) != 0 );
	CHECK( cmd_parse_milli( "-1", 2, &v ) != 0 );
	CHECK( cmd_parse_milli( "1e3", 3, &v ) != 0 );
	CHECK( cmd_parse_milli( ".", 1, &v ) != 0 );
	CHECK( cmd_parse_milli( "", 0, &v ) != 0 );
	CHECK( cmd_parse_milli( "99999999999", 11, &v ) != 0 );

	cmd_t c;
	cmd_parse( "set 9.00 1.50", &c );
	CHECK( c.kind == CMD_SET && c.mv == 9000 && c.ma == 1500 );
	cmd_parse( "  SET   5   2  ", &c );
	CHECK( c.kind == CMD_SET && c.mv == 5000 && c.ma == 2000 );
	cmd_parse( "set 9", &c );
	CHECK( c.kind == CMD_ERROR );
	cmd_parse( "set 9 1 2", &c );
	CHECK( c.kind == CMD_ERROR );
	cmd_parse( "set a 1", &c );
	CHECK( c.kind == CMD_ERROR );
	cmd_parse( "set 31 1", &c );
	CHECK( c.kind == CMD_ERROR ); // above CMD_MAX_MV
	cmd_parse( "set 9 11", &c );
	CHECK( c.kind == CMD_ERROR ); // above CMD_MAX_MA
	cmd_parse( "5v", &c );
	CHECK( c.kind == CMD_5V );
	cmd_parse( "5V", &c );
	CHECK( c.kind == CMD_5V );
	cmd_parse( "5v now", &c );
	CHECK( c.kind == CMD_ERROR );
	cmd_parse( "status", &c );
	CHECK( c.kind == CMD_STATUS );
	cmd_parse( "Caps", &c );
	CHECK( c.kind == CMD_CAPS );
	cmd_parse( "help", &c );
	CHECK( c.kind == CMD_HELP );
	cmd_parse( "", &c );
	CHECK( c.kind == CMD_NONE );
	cmd_parse( "   ", &c );
	CHECK( c.kind == CMD_NONE );
	cmd_parse( "reboot", &c );
	CHECK( c.kind == CMD_ERROR );
	cmd_parse( "settings", &c );
	CHECK( c.kind == CMD_ERROR );
}

// limit (control panel D44).
static void test_cmd_limit( void )
{
	cmd_t c;
	cmd_parse( "limit", &c );
	CHECK( c.kind == CMD_LIMIT && c.form == LIM_QUERY );
	cmd_parse( "LIMIT On", &c );
	CHECK( c.kind == CMD_LIMIT && c.form == LIM_ON );
	cmd_parse( "limit off", &c );
	CHECK( c.kind == CMD_LIMIT && c.form == LIM_OFF );
	cmd_parse( "limit 4.00 12.00 2.00", &c );
	CHECK( c.kind == CMD_LIMIT && c.form == LIM_SET && c.minMv == 4000 && c.maxMv == 12000 && c.maxMa == 2000 );
	cmd_parse( "limit 4.01 11.99 2.049", &c );
	CHECK( c.kind == CMD_LIMIT && c.minMv == 4010 && c.maxMv == 11990 && c.maxMa == 2049 );
	const char *bad[] = { "limit maybe", "limit on off", "limit 4 12", "limit 4 12 x",
		"limit 31 40 2", "limit 4 12 11" };
	for ( unsigned i = 0; i < sizeof( bad ) / sizeof( bad[0] ); i++ )
	{
		cmd_parse( bad[i], &c );
		CHECK( c.kind == CMD_ERROR && c.err && c.err[0] == 'u' ); // "use: limit, ..."
	}
	cmd_parse( "limit 4 12 2 1", &c ); // 5 words: the general error
	CHECK( c.kind == CMD_ERROR );
}

// preset and readback (control panel D59).
static void test_cmd_preset_readback( void )
{
	cmd_t c;
	cmd_parse( "preset", &c );
	CHECK( c.kind == CMD_PRESET && c.form == PRE_LIST );
	cmd_parse( "Preset USE 1", &c );
	CHECK( c.kind == CMD_PRESET && c.form == PRE_USE && c.slot == 1 );
	cmd_parse( "preset save 10", &c );
	CHECK( c.kind == CMD_PRESET && c.form == PRE_SAVE && c.slot == 10 );
	const char *bad[] = { "preset use", "preset use 0", "preset use 11", "preset save 1.5", "preset save x",
		"preset clear 1", "preset 3", "preset use 1 2", "preset use 010" };
	for ( unsigned i = 0; i < sizeof( bad ) / sizeof( bad[0] ); i++ )
	{
		cmd_parse( bad[i], &c );
		CHECK( c.kind == CMD_ERROR && c.err && strcmp( c.err, "use: preset, preset use <1-10> or preset save <1-10>" ) == 0 );
	}
	cmd_parse( "readback", &c );
	CHECK( c.kind == CMD_READBACK && c.form == RBF_QUERY );
	cmd_parse( "readback on", &c );
	CHECK( c.kind == CMD_READBACK && c.form == RBF_ON );
	cmd_parse( "readback OFF", &c );
	CHECK( c.kind == CMD_READBACK && c.form == RBF_OFF );
	cmd_parse( "readback check", &c );
	CHECK( c.kind == CMD_READBACK && c.form == RBF_CHECK );
	const char *bad2[] = { "readback now", "readback on off", "readback check 1" };
	for ( unsigned i = 0; i < sizeof( bad2 ) / sizeof( bad2[0] ); i++ )
	{
		cmd_parse( bad2[i], &c );
		CHECK( c.kind == CMD_ERROR && c.err &&
			strcmp( c.err, "use: readback, readback on, readback off or readback check" ) == 0 );
	}
}

int main( void )
{
	test_cmd();
	test_cmd_limit();
	test_cmd_preset_readback();
	return test_summary();
}
