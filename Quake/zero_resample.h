/*
Copyright (C) 2026 Zero Engine contributors

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/
// Zero: sample-rate conversion for loaded sound effects (no engine dependencies, tested in tools/sound)

#ifndef ZERO_RESAMPLE_H
#define ZERO_RESAMPLE_H

/* Number of output frames for `inframes` input frames at the given rates. */
int Zero_ResampleLength (int inframes, int inrate, int outrate);

/* Converts PCM `in` (8-bit unsigned or 16-bit little-endian signed, 1 or 2
   interleaved channels) to mono at `outrate`, writing `outcount` frames:
   16-bit samples when outwidth is 2, signed 8-bit when 1. Stereo is mixed to
   mono (positional sounds are spatialised by the mixer). Windowed-sinc
   interpolation; when decimating the cutoff follows the output Nyquist, so
   neither imaging (the metallic edge of sample doubling) nor aliasing occurs. */
void Zero_Resample (const unsigned char *in, int inframes, int inrate, int inwidth, int inchannels,
                    void *out, int outcount, int outrate, int outwidth);

#endif
