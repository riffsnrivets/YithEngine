/*
Copyright (C) 2026 Zero Engine contributors

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/
// Zero: sample-rate conversion for loaded sound effects.
//
// Quake converted every sound to the mixing rate by repeating or dropping
// samples. With the mixer at 44.1 kHz a 22 kHz sound was played with each
// sample doubled (a metallic image above 11 kHz), and the engine hid it with
// a 5 kHz low-pass over the whole mix. This converter interpolates with a
// Blackman-windowed sinc instead; it runs once per sound at load time.

#include <math.h>
#include <stdint.h>
#include "zero_resample.h"

#define ZR_ZEROS	16	/* zero crossings each side of the kernel centre (8 left a 23 kHz tone 9 dB under its alias) */
#define ZR_GUARD	0.95	/* decimation cutoff as a fraction of the output Nyquist: room for the transition band */
#define ZR_STEPS	512	/* table entries per unit of kernel distance */

static float	zr_table[ZR_ZEROS * ZR_STEPS + 2];
static int	zr_ready;

static void ZR_Init (void)
{
	int i;
	const double pi = 3.14159265358979323846;
	for (i = 0; i <= ZR_ZEROS * ZR_STEPS + 1; i++)
	{
		double x = (double) i / ZR_STEPS;
		double sinc = (i == 0) ? 1.0 : sin (pi * x) / (pi * x);
		double w = x / ZR_ZEROS;	/* 0 .. 1 over the half window */
		double blackman = (w >= 1.0) ? 0.0 : 0.42 + 0.5 * cos (pi * w) + 0.08 * cos (2.0 * pi * w);
		zr_table[i] = (float) (sinc * blackman);
	}
	zr_ready = 1;
}

/* kernel value at distance x (in units of the cutoff period), linear between table entries */
static float ZR_Kernel (double x)
{
	double p;
	int i;
	if (x < 0)
		x = -x;
	if (x >= ZR_ZEROS)
		return 0.0f;
	p = x * ZR_STEPS;
	i = (int) p;
	return zr_table[i] + (zr_table[i + 1] - zr_table[i]) * (float) (p - i);
}

/* input frame `k` as a mono sample in -32768..32767 (stereo averaged) */
static float ZR_Sample (const unsigned char *in, int k, int inwidth, int inchannels)
{
	int c;
	float sum = 0.0f;
	for (c = 0; c < inchannels; c++)
	{
		int idx = k * inchannels + c;
		if (inwidth == 2)
			sum += (float) (int16_t) (in[idx * 2] | (in[idx * 2 + 1] << 8));
		else
			sum += (float) (((int) in[idx] - 128) << 8);
	}
	return sum / inchannels;
}

int Zero_ResampleLength (int inframes, int inrate, int outrate)
{
	return (int) ((int64_t) inframes * outrate / inrate);
}

void Zero_Resample (const unsigned char *in, int inframes, int inrate, int inwidth, int inchannels,
                    void *out, int outcount, int outrate, int outwidth)
{
	int n;
	const double step = (double) inrate / outrate;		/* input frames per output frame */
	const double fc = (outrate < inrate) ? ZR_GUARD * outrate / inrate : 1.0;	/* cutoff, fraction of input Nyquist */
	const double reach = ZR_ZEROS / fc;			/* kernel half-width in input frames */

	if (!zr_ready)
		ZR_Init ();

	for (n = 0; n < outcount; n++)
	{
		double t = n * step;	/* position in input frames */
		float v;
		if (inrate == outrate)
			v = (n < inframes) ? ZR_Sample (in, n, inwidth, inchannels) : 0.0f;
		else
		{
			int k, k0 = (int) ceil (t - reach), k1 = (int) floor (t + reach);
			double acc = 0.0, wsum = 0.0;
			for (k = k0; k <= k1; k++)
			{
				double w = ZR_Kernel ((t - k) * fc);
				wsum += w;	/* frames outside the sound count as silence */
				if (k >= 0 && k < inframes)
					acc += w * ZR_Sample (in, k, inwidth, inchannels);
			}
			v = (wsum > 0.0) ? (float) (acc / wsum) : 0.0f;
		}
		if (v > 32767.0f)
			v = 32767.0f;
		else if (v < -32768.0f)
			v = -32768.0f;
		if (outwidth == 2)
			((int16_t *) out)[n] = (int16_t) lrintf (v);
		else
			((signed char *) out)[n] = (signed char) (lrintf (v) >> 8);
	}
}
