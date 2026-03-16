/* fft.c – FFTW3 float, Hanning-Fenster, fftshift, dB-Ausgabe */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <fftw3.h>

#include "config.h"
#include "fft.h"

static fftwf_complex  *g_in   = NULL;
static fftwf_complex  *g_out  = NULL;
static fftwf_plan      g_plan;
static float           g_window[FFT_SIZE];

void fft_init(void)
{
    g_in  = (fftwf_complex *)fftwf_malloc(sizeof(fftwf_complex) * FFT_SIZE);
    g_out = (fftwf_complex *)fftwf_malloc(sizeof(fftwf_complex) * FFT_SIZE);
    g_plan = fftwf_plan_dft_1d(FFT_SIZE, g_in, g_out, FFTW_FORWARD, FFTW_ESTIMATE);

    /* Hanning-Fenster vorberechnen */
    for (int k = 0; k < FFT_SIZE; k++)
        g_window[k] = 0.5f * (1.0f - cosf(2.0f * (float)M_PI * k / (FFT_SIZE - 1)));
}

void fft_process(const float *i_buf, const float *q_buf, float *out_db)
{
    /* Eingabe befüllen */
    for (int k = 0; k < FFT_SIZE; k++) {
        g_in[k][0] = i_buf[k] * g_window[k];
        g_in[k][1] = q_buf[k] * g_window[k];
    }

    fftwf_execute(g_plan);

    /* fftshift + Magnitude in dB */
    for (int k = 0; k < FFT_SIZE; k++) {
        int idx = (k + FFT_SIZE / 2) % FFT_SIZE;
        float re  = g_out[idx][0];
        float im  = g_out[idx][1];
        float mag = sqrtf(re * re + im * im);
        /* wie Spectropi: kein FFT-Size-Normfaktor */
        out_db[k] = 20.0f * log10f(mag + 1e-12f) - 45.0f;
    }
}

void fft_cleanup(void)
{
    if (g_plan) fftwf_destroy_plan(g_plan);
    if (g_in)   fftwf_free(g_in);
    if (g_out)  fftwf_free(g_out);
    g_in   = NULL;
    g_out  = NULL;
}
