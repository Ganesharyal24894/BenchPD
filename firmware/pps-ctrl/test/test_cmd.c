// Host tests for src/app/cmd: the command parser.
// Build and run: "make test" in firmware/pps-ctrl/.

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

int main( void )
{
	test_cmd();
	return test_summary();
}
