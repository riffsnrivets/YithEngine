/* Zero: tests for Quake/zero_resample.c — measures what the old sample repeat/drop did and what the
   windowed-sinc converter does, on pure tones (dB numbers, not listening impressions).

   gcc -O2 -I../../Quake test_resample.c ../../Quake/zero_resample.c -lm -o test_resample && ./test_resample
*/
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "zero_resample.h"

static const double PI = 3.14159265358979323846;
static int fails;

static void expect (const char *what, int ok)
{
	printf ("  %s %s\n", ok ? "PASS" : "FAIL", what);
	fails += !ok;
}

/* 16-bit mono tone (or stereo with the given right-channel gain) */
static unsigned char *tone (int frames, int rate, double hz, double amp, int channels, double right)
{
	unsigned char *b = malloc ((size_t) frames * channels * 2);
	int i, c;
	for (i = 0; i < frames; i++)
		for (c = 0; c < channels; c++)
		{
			int16_t v = (int16_t) lrint (amp * (c ? right : 1.0) * sin (2 * PI * hz * i / rate));
			b[(i * channels + c) * 2] = (unsigned char) (v & 255);
			b[(i * channels + c) * 2 + 1] = (unsigned char) ((v >> 8) & 255);
		}
	return b;
}

/* least-squares amplitude of a tone at hz in x (skipping the edges), and the residual after removing it */
static void fit (const int16_t *x, int n, int rate, double hz, double *amp, double *residual_db)
{
	double ss = 0, sc = 0, s2 = 0, c2 = 0, sig = 0, res = 0, a, b;
	int i, lo = n / 10, hi = n - n / 10;
	for (i = lo; i < hi; i++)
	{
		double s = sin (2 * PI * hz * i / rate), c = cos (2 * PI * hz * i / rate);
		ss += x[i] * s; sc += x[i] * c; s2 += s * s; c2 += c * c;
	}
	a = ss / s2; b = sc / c2;
	for (i = lo; i < hi; i++)
	{
		double m = a * sin (2 * PI * hz * i / rate) + b * cos (2 * PI * hz * i / rate);
		sig += m * m; res += (x[i] - m) * (x[i] - m);
	}
	*amp = sqrt (a * a + b * b);
	*residual_db = 10 * log10 (res / sig + 1e-30);
}

/* Quake's old conversion: output n takes input floor(n*step) */
static void old_resample (const unsigned char *in, int inrate, int16_t *out, int outcount, int outrate)
{
	int n;
	for (n = 0; n < outcount; n++)
	{
		int k = (int) ((int64_t) n * inrate / outrate);
		out[n] = (int16_t) (in[k * 2] | (in[k * 2 + 1] << 8));
	}
}

int main (void)
{
	int frames = 22050, outn;
	double amp, res_new, res_old;
	unsigned char *in;
	int16_t *a, *b;

	printf ("Zero_Resample\n");

	/* 1. 22050 -> 44100, 5 kHz tone: the pistol-sound case */
	in = tone (frames, 22050, 5000, 20000, 1, 0);
	outn = Zero_ResampleLength (frames, 22050, 44100);
	a = malloc (outn * 2); b = malloc (outn * 2);
	Zero_Resample (in, frames, 22050, 2, 1, a, outn, 44100, 2);
	old_resample (in, 22050, b, outn, 44100);
	fit (a, outn, 44100, 5000, &amp, &res_new);
	fit (b, outn, 44100, 5000, &amp, &res_old);
	printf ("  22.05k->44.1k 5 kHz: everything that is not the tone: old %.1f dB, new %.1f dB\n", res_old, res_new);
	expect ("upsampling leaves < -60 dB of error (old method < -20 dB is not enough)", res_new < -60);
	expect ("new method at least 40 dB cleaner than sample repeat", res_old - res_new > 40);
	fit (a, outn, 44100, 5000, &amp, &res_new);
	expect ("tone level kept within 0.1 dB", fabs (20 * log10 (amp / 20000)) < 0.1);
	free (in); free (a); free (b);

	/* 1b. high end of a 22 kHz sound (where the pistol's crack lives) must not be dulled */
	{
		double hz[3] = { 7000, 9000, 10000 }, lim[3] = { 0.5, 1.0, 3.0 };
		int t;
		for (t = 0; t < 3; t++)
		{
			char msg[96];
			in = tone (frames, 22050, hz[t], 20000, 1, 0);
			outn = Zero_ResampleLength (frames, 22050, 44100);
			a = malloc (outn * 2);
			Zero_Resample (in, frames, 22050, 2, 1, a, outn, 44100, 2);
			fit (a, outn, 44100, hz[t], &amp, &res_new);
			printf ("  22.05k->44.1k %.0f Hz: level %+.2f dB\n", hz[t], 20 * log10 (amp / 20000));
			snprintf (msg, sizeof msg, "%.0f Hz kept within %.1f dB", hz[t], lim[t]);
			expect (msg, fabs (20 * log10 (amp / 20000)) < lim[t]);
			free (in); free (a);
		}
		frames = 22050;
	}

	/* 2. 11025 -> 44100 (original Quake sounds), 2 kHz */
	frames = 11025;
	in = tone (frames, 11025, 2000, 20000, 1, 0);
	outn = Zero_ResampleLength (frames, 11025, 44100);
	a = malloc (outn * 2);
	Zero_Resample (in, frames, 11025, 2, 1, a, outn, 44100, 2);
	fit (a, outn, 44100, 2000, &amp, &res_new);
	printf ("  11.025k->44.1k 2 kHz: error %.1f dB\n", res_new);
	expect ("x4 upsampling error < -60 dB", res_new < -60);
	free (in); free (a);

	/* 3. 48000 -> 44100 with a 23 kHz tone: above the output Nyquist, must not fold back as a 21.1 kHz alias */
	frames = 48000;
	in = tone (frames, 48000, 23000, 20000, 1, 0);
	outn = Zero_ResampleLength (frames, 48000, 44100);
	a = malloc (outn * 2);
	Zero_Resample (in, frames, 48000, 2, 1, a, outn, 44100, 2);
	fit (a, outn, 44100, 44100 - 23000, &amp, &res_new);
	printf ("  48k->44.1k 23 kHz: alias at 21.1 kHz %.1f dB below the input\n", 20 * log10 (20000 / (amp + 1e-9)));
	/* 22-24 kHz can only fold to 20-22 kHz here, above hearing: a modest margin is enough */
	expect ("48k: inaudible-band alias suppressed by > 20 dB", 20 * log10 (20000 / (amp + 1e-9)) > 20);
	free (in); free (a);

	/* 3b. 96000 -> 44100 with a 30 kHz tone: it would fold to 14.1 kHz, right in the audible band */
	frames = 96000;
	in = tone (frames, 96000, 30000, 20000, 1, 0);
	outn = Zero_ResampleLength (frames, 96000, 44100);
	a = malloc (outn * 2);
	Zero_Resample (in, frames, 96000, 2, 1, a, outn, 44100, 2);
	fit (a, outn, 44100, 44100 - 30000, &amp, &res_new);
	printf ("  96k->44.1k 30 kHz: alias at 14.1 kHz %.1f dB below the input\n", 20 * log10 (20000 / (amp + 1e-9)));
	expect ("audible-band alias suppressed by > 70 dB", 20 * log10 (20000 / (amp + 1e-9)) > 70);
	free (in); free (a);

	/* 3c. decimation keeps the audible top: 48k -> 44.1k at 16 kHz */
	frames = 48000;
	in = tone (frames, 48000, 16000, 20000, 1, 0);
	outn = Zero_ResampleLength (frames, 48000, 44100);
	a = malloc (outn * 2);
	Zero_Resample (in, frames, 48000, 2, 1, a, outn, 44100, 2);
	fit (a, outn, 44100, 16000, &amp, &res_new);
	printf ("  48k->44.1k 16 kHz: level %+.2f dB\n", 20 * log10 (amp / 20000));
	expect ("16 kHz kept within 1 dB when decimating", fabs (20 * log10 (amp / 20000)) < 1.0);
	free (in); free (a);

	/* 4. stereo is mixed to mono: right channel at half level -> 0.75 of the left */
	frames = 22050;
	in = tone (frames, 22050, 1000, 20000, 2, 0.5);
	a = malloc (frames * 2);
	Zero_Resample (in, frames, 22050, 2, 2, a, frames, 22050, 2);
	fit (a, frames, 22050, 1000, &amp, &res_new);
	expect ("stereo mixed to mono at (L+R)/2", fabs (amp - 15000) < 2);
	free (in); free (a);

	/* 5. same rate, mono 16-bit: bit-exact copy */
	{
		int i, same = 1;
		in = tone (1000, 22050, 3000, 30000, 1, 0);
		a = malloc (2000);
		Zero_Resample (in, 1000, 22050, 2, 1, a, 1000, 22050, 2);
		for (i = 0; i < 1000; i++)
			same &= a[i] == (int16_t) (in[i * 2] | (in[i * 2 + 1] << 8));
		expect ("equal rates copy samples bit for bit", same);
		free (in); free (a);
	}

	/* 6. 8-bit input */
	{
		unsigned char u8[4] = { 128, 255, 0, 128 };
		int16_t o[4];
		Zero_Resample (u8, 4, 11025, 1, 1, o, 4, 11025, 2);
		expect ("8-bit unsigned read as signed 16-bit", o[0] == 0 && o[1] == 127 * 256 && o[2] == -128 * 256);
	}

	/* 7. a full-scale square wave does not wrap around when the kernel rings past the limits */
	{
		int i, ok = 1;
		frames = 2000;
		in = malloc (frames * 2);
		for (i = 0; i < frames; i++)
		{
			int16_t v = ((i / 20) & 1) ? -32768 : 32767;
			in[i * 2] = (unsigned char) (v & 255); in[i * 2 + 1] = (unsigned char) ((v >> 8) & 255);
		}
		outn = Zero_ResampleLength (frames, 22050, 44100);
		a = malloc (outn * 2);
		Zero_Resample (in, frames, 22050, 2, 1, a, outn, 44100, 2);
		for (i = 1; i < outn; i++)
			if (abs (a[i] - a[i - 1]) > 40000)	/* a jump across the whole range = wrap-around */
				ok = 0;
		expect ("clipping instead of wrap-around on overshoot", ok);
		free (in); free (a);
	}

	printf (fails ? "FAILED: %d\n" : "all passed\n", fails);
	return fails != 0;
}
