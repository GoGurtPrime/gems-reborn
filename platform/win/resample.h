/* resample.h - streaming stereo sample-rate converter (windowed sinc).
 *
 * Plain C99.  The converter pulls source frames through a callback as it
 * needs them, so the caller never has to guess how many to produce. */
#ifndef GEMS_RESAMPLE_H
#define GEMS_RESAMPLE_H

#include <stddef.h>
#include <stdint.h>

typedef struct resampler resampler;

/* Delivers up to `frames` interleaved stereo int16 frames (always all of
 * them) into `dst`. */
typedef void (*resample_pull_fn)(void *user, int16_t *dst, size_t frames);

resampler *resampler_create(double in_rate, double out_rate);
void resampler_destroy(resampler *r);
void resampler_reset(resampler *r);

/* Writes `frames` interleaved stereo float frames (range -1..1 for full
 * scale int16 input). */
void resampler_process(resampler *r, float *out, size_t frames, resample_pull_fn pull, void *user);

#endif
