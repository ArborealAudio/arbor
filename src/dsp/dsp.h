#ifndef DSP_H
#define DSP_H

#include <math.h>

#define PI M_PI
#define TWO_PI (2 * PI)
#define EULER M_E
#define SQRT2 M_SQRT2
#define SQRT1_2 M_SQRT1_2

typedef struct {
    f32 **data;
    u32 num_frames;
    u32 num_ch;
} AudioBuffer32;

typedef struct {
    f64 **data;
    u32 num_frames;
    u32 num_ch;
} AudioBuffer64;


static inline f64 db2lin(f64 db) {
    return pow(10.0, db / 20.0);
}

static inline f64 lin2db(f64 x) {
    return 20.0 * log(x);
}

static inline f32 db2linf(f32 db) {
    return powf(10.f, db / 20.f);
}

static inline f32 lin2dbf(f32 x) {
    return 20.f * logf(x);
}

static inline f32 mapf(f32 x, f32 min, f32 max) {
    return (x * (max - min)) + min;
}

static inline f32 mapLogf(f32 x, f32 min, f32 max) {
    f32 lmax = log10f(max);
    f32 lmin = log10f(min);
    return powf(10.f, x * (lmax - lmin) + lmin);
}

static inline f32 clamp(f32 x, f32 min, f32 max) {
    return fmaxf(min, fminf(x, max));
}

//
// IIR FILTER
//

typedef enum {
    IIR_Filter_Lowpass,
    IIR_Filter_Highpass,
    IIR_Filter_Bandpass,
    IIR_Filter_FirstOrderLowpass,
    IIR_Filter_FirstOrderHighpass,
    IIR_Filter_FirstOrderLowshelf,
    IIR_Filter_FirstOrderHighshelf,
    // TODO Replaced with "Vicanek" matched biquad filter
    IIR_Filter_Peak,
    IIR_Filter_Type_Count,
} IIR_FilterType;

/*
    The preferred way to init a Filter is to use designated initializers, like so:
        Filter f = (Filter){
            .type = Filter_Lowpass,
            .cutoff = 812,
            .reso = SQRT1_2
        };
*/
typedef struct {
    IIR_FilterType type;
    f32 a1, a2, b0, b1, b2;
    f32 cutoff;
    f32 reso;
    f32 gain;
    f32 xn[2];
    f32 yn[2];
    f64 sample_rate;
} IIR_Filter;

static void filter_reset(IIR_Filter *f);
static void filter_set_coeffs(IIR_Filter *f);
static void filter_set_cutoff(IIR_Filter *f, f32 cutoff);
static void filter_set_reso(IIR_Filter *f, f32 reso);
static void filter_set_gain(IIR_Filter *f, f32 gain);
static void filter_set_type(IIR_Filter *f, IIR_FilterType type);
static void filter_set_sample_rate(IIR_Filter *f, f64 sample_rate);
static f64 filter_process_sample(IIR_Filter *f, f64 sample);
static void filter_process(IIR_Filter *f, const f64 *in, f64 *out, u32 num_frames);

typedef struct {
    f32 a;
    f64 xn;
    f64 yn;
} DCBlock_Filter;

// Create a DC blocking filter, supply a float close to 1, e.g. 0.995
// Lower values will attenuate varying DC levels faster, at the cost of greater LF attenuation
static DCBlock_Filter dc_block_create(f64 alpha);
static f64 dc_block_process_sample(DCBlock_Filter *f, f64 in);

#include "lr_filter.h"
#include "fft.h"
#include "convolution.h"

#endif
