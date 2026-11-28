/*
Zero Engine -- own strtod for builds whose C runtime cannot be trusted on old CPUs
Copyright (C) 2026 Quake Zero project

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

Why this exists
  The 32-bit MinGW-w64 runtime that ships with MSYS2 replaces strtod with its own
  (gdtoa), and that copy is compiled for Pentium 4: it contains SSE2 instructions with
  no CPU check, so a Pentium II / III build dies in the first number Lua reads.
  Makefile.w32 defines ZERO_OWN_STRTOD and Lua and the .zsk reader call this instead.

What it does
  Decimal numbers only: [space][sign]digits[.digits][e[sign]digits]. No hex, no inf/nan
  (Lua parses hex itself and rejects inf/nan; .zsk files never contain them).
  Up to 19 significant digits are kept exactly in a 64-bit integer and scaled by a power
  of ten in long double (x87 extended precision: powers up to 1e27 are exact there), then
  rounded to double. The result is within one unit in the last place of the correctly
  rounded value and identical on every run and every machine, which is what the
  behaviour trace needs. It is not a certified correctly-rounding strtod.
*/

#include <stddef.h>

double Zero_strtod (const char *s, char **endptr)
{
	static const long double p10[28] = {
		1e0L, 1e1L, 1e2L, 1e3L, 1e4L, 1e5L, 1e6L, 1e7L, 1e8L, 1e9L,
		1e10L, 1e11L, 1e12L, 1e13L, 1e14L, 1e15L, 1e16L, 1e17L, 1e18L, 1e19L,
		1e20L, 1e21L, 1e22L, 1e23L, 1e24L, 1e25L, 1e26L, 1e27L
	};
	const char		*p = s;
	unsigned long long	m = 0;
	long double		v;
	int			neg = 0, any = 0, exp10 = 0;

	while (*p == ' ' || (*p >= '\t' && *p <= '\r'))
		p++;
	if (*p == '+' || *p == '-')
	{
		neg = (*p == '-');
		p++;
	}
	for (; *p >= '0' && *p <= '9'; p++)
	{
		any = 1;
		if (m < 1000000000000000000ULL)
			m = m * 10 + (unsigned)(*p - '0');
		else
			exp10++;		/* digit dropped: the value is 10 times what m says */
	}
	if (*p == '.')
	{
		const char *q = p + 1;
		for (; *q >= '0' && *q <= '9'; q++)
		{
			any = 1;
			if (m < 1000000000000000000ULL)
			{
				m = m * 10 + (unsigned)(*q - '0');
				exp10--;
			}
		}
		if (any)
			p = q;
	}
	if (!any)
	{
		if (endptr)
			*endptr = (char *) s;
		return 0.0;
	}
	if (*p == 'e' || *p == 'E')
	{
		const char	*q = p + 1;
		int		eneg = 0, e = 0, ok = 0;
		if (*q == '+' || *q == '-')
		{
			eneg = (*q == '-');
			q++;
		}
		for (; *q >= '0' && *q <= '9'; q++)
		{
			ok = 1;
			if (e < 100000)
				e = e * 10 + (*q - '0');
		}
		if (ok)
		{
			exp10 += eneg ? -e : e;
			p = q;
		}
	}
	if (endptr)
		*endptr = (char *) p;

	if (m == 0)
		return neg ? -0.0 : 0.0;
	v = (long double) m;
	if (exp10 > 0)
	{
		if (exp10 > 400)
			exp10 = 400;		/* far past the largest double: overflows to infinity below */
		for (; exp10 > 27; exp10 -= 27)
			v *= p10[27];
		v *= p10[exp10];
	}
	else if (exp10 < 0)
	{
		exp10 = -exp10;
		if (exp10 > 400)
			exp10 = 400;		/* far below the smallest double: underflows to zero below */
		for (; exp10 > 27; exp10 -= 27)
			v /= p10[27];
		v /= p10[exp10];
	}
	return neg ? -(double) v : (double) v;
}
