#pragma once
/* ── AtlantisOS-Sonde – RTL-SDR Quelle ──────────────────────────────── */
#include <stdint.h>

/* Callback-Typ für dekodierte PCM-Daten (48 kHz mono) */
typedef void (*pcm_feed_fn)(const int16_t *pcm, int n, void *ctx);

int  rtl_source_open(int dev_idx, uint32_t freq_hz, int gain_tenths, int ppm);
void rtl_source_run(pcm_feed_fn cb, void *ctx);
void rtl_source_stop(void);
void rtl_source_close(void);
int  rtl_source_set_freq(uint32_t freq_hz);  /* Frequenz im laufenden Betrieb ändern */
void rtl_source_reset_demod(void);           /* FM-Demod-Zustand zurücksetzen */

/* IQ-Puffer-API für FFT/Spektrum */
int  rtl_iq_pop(float *i_buf, float *q_buf, int max);
int  rtl_iq_wait(int need);
void rtl_iq_set_done(void);
void rtl_iq_flush(void);                     /* IQ-Ringpuffer leeren */
