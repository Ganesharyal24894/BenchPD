// Command line parser. See cmd.h.

#include <stdbool.h>

#include "app/cmd.h"

static char lower( char ch )
{
	return ( ch >= 'A' && ch <= 'Z' ) ? (char)( ch - 'A' + 'a' ) : ch;
}

static int is_space( char ch )
{
	return ch == ' ' || ch == '\t';
}

// Compare a token with a lower-case word.
static int word_is( const char *s, int len, const char *word )
{
	int i = 0;
	for ( ; i < len && word[i]; i++ )
		if ( lower( s[i] ) != word[i] )
			return 0;
	return i == len && word[i] == 0;
}

int cmd_parse_milli( const char *s, int len, uint32_t *out )
{
	uint32_t whole = 0;
	uint32_t frac = 0;
	int digits = 0;
	int fracDigits = -1; // -1: no decimal point yet
	for ( int i = 0; i < len; i++ )
	{
		char ch = s[i];
		if ( ch == '.' )
		{
			if ( fracDigits >= 0 )
				return -1;
			fracDigits = 0;
			continue;
		}
		if ( ch < '0' || ch > '9' )
			return -1;
		if ( fracDigits >= 0 )
		{
			if ( ++fracDigits > 3 )
				return -1;
			frac = frac * 10u + (uint32_t)( ch - '0' );
		}
		else
		{
			if ( whole > 1000u )
				return -1; // stops an overflow; the caller has lower limits
			whole = whole * 10u + (uint32_t)( ch - '0' );
		}
		digits++;
	}
	if ( digits == 0 )
		return -1;
	for ( int f = fracDigits < 0 ? 0 : fracDigits; f < 3; f++ )
		frac *= 10u;
	*out = whole * 1000u + frac;
	return 0;
}

void cmd_parse( const char *line, cmd_t *c )
{
	const char *tok[4];
	int len[4];
	int n = 0;
	const char *p = line;

	c->kind = CMD_NONE;
	c->mv = c->ma = 0;
	c->form = LIM_QUERY;
	c->slot = 0;
	c->minMv = c->maxMv = c->maxMa = 0;
	c->err = 0;

	while ( *p )
	{
		while ( is_space( *p ) )
			p++;
		if ( !*p )
			break;
		if ( n == 4 )
		{
			c->kind = CMD_ERROR;
			c->err = "too many words";
			return;
		}
		tok[n] = p;
		while ( *p && !is_space( *p ) )
			p++;
		len[n] = (int)( p - tok[n] );
		n++;
	}
	if ( n == 0 )
		return;

	if ( word_is( tok[0], len[0], "set" ) )
	{
		if ( n != 3 )
		{
			c->kind = CMD_ERROR;
			c->err = "use: set <V> <A>, for example set 9.00 1.50";
			return;
		}
		if ( cmd_parse_milli( tok[1], len[1], &c->mv ) != 0 || c->mv > CMD_MAX_MV )
		{
			c->kind = CMD_ERROR;
			c->err = "bad voltage: use a number such as 9.00 (at most 3 decimals)";
			return;
		}
		if ( cmd_parse_milli( tok[2], len[2], &c->ma ) != 0 || c->ma > CMD_MAX_MA )
		{
			c->kind = CMD_ERROR;
			c->err = "bad current: use a number such as 1.50 (at most 3 decimals)";
			return;
		}
		c->kind = CMD_SET;
		return;
	}

	if ( word_is( tok[0], len[0], "limit" ) )
	{
		static const char *const use =
			"use: limit, limit on, limit off or limit <minV> <maxV> <maxA>, for example limit 4.00 12.00 2.00";
		c->kind = CMD_LIMIT;
		if ( n == 1 )
			c->form = LIM_QUERY;
		else if ( n == 2 && word_is( tok[1], len[1], "on" ) )
			c->form = LIM_ON;
		else if ( n == 2 && word_is( tok[1], len[1], "off" ) )
			c->form = LIM_OFF;
		else if ( n == 4 && cmd_parse_milli( tok[1], len[1], &c->minMv ) == 0 && c->minMv <= CMD_MAX_MV &&
			cmd_parse_milli( tok[2], len[2], &c->maxMv ) == 0 && c->maxMv <= CMD_MAX_MV &&
			cmd_parse_milli( tok[3], len[3], &c->maxMa ) == 0 && c->maxMa <= CMD_MAX_MA )
			c->form = LIM_SET;
		else
		{
			c->kind = CMD_ERROR;
			c->err = use;
		}
		return;
	}

	if ( word_is( tok[0], len[0], "preset" ) )
	{
		c->kind = CMD_PRESET;
		c->form = PRE_LIST;
		if ( n == 1 )
			return;
		// Slot 1-10: digits only, no leading zero.
		int k = 0;
		bool ok = n == 3 && len[2] <= 2 && tok[2][0] != '0';
		for ( int i = 0; ok && i < len[2]; i++ )
		{
			ok = tok[2][i] >= '0' && tok[2][i] <= '9';
			k = k * 10 + ( tok[2][i] - '0' );
		}
		ok = ok && k >= 1 && k <= 10;
		if ( ok && word_is( tok[1], len[1], "use" ) )
			c->form = PRE_USE;
		else if ( ok && word_is( tok[1], len[1], "save" ) )
			c->form = PRE_SAVE;
		else
		{
			c->kind = CMD_ERROR;
			c->err = "use: preset, preset use <1-10> or preset save <1-10>";
			return;
		}
		c->slot = k;
		return;
	}

	if ( word_is( tok[0], len[0], "readback" ) )
	{
		c->kind = CMD_READBACK;
		c->form = RBF_QUERY;
		if ( n == 2 && word_is( tok[1], len[1], "on" ) )
			c->form = RBF_ON;
		else if ( n == 2 && word_is( tok[1], len[1], "off" ) )
			c->form = RBF_OFF;
		else if ( n == 2 && word_is( tok[1], len[1], "check" ) )
			c->form = RBF_CHECK;
		else if ( n != 1 )
		{
			c->kind = CMD_ERROR;
			c->err = "use: readback, readback on, readback off or readback check";
		}
		return;
	}

	int kind = CMD_ERROR;
	if ( word_is( tok[0], len[0], "5v" ) )
		kind = CMD_5V;
	else if ( word_is( tok[0], len[0], "status" ) )
		kind = CMD_STATUS;
	else if ( word_is( tok[0], len[0], "caps" ) )
		kind = CMD_CAPS;
	else if ( word_is( tok[0], len[0], "help" ) )
		kind = CMD_HELP;

	if ( kind == CMD_ERROR )
	{
		c->kind = CMD_ERROR;
		c->err = "unknown command (type help)";
		return;
	}
	if ( n != 1 )
	{
		c->kind = CMD_ERROR;
		c->err = "this command has no arguments";
		return;
	}
	c->kind = kind;
}
