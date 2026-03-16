#pragma once
/* ── AtlantisOS-Sonde – FFT Interface ────────────────────────────────── */

void fft_init(void);
void fft_process(const float *i_buf, const float *q_buf, float *out_db);
void fft_cleanup(void);
