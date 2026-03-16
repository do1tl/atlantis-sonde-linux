/* rtl_source.c – RTL-SDR Capture, FM-Demodulation, IQ-Puffer
 *
 * Läuft als eigener Thread via rtl_source_run().
 * Liefert:
 *   1) PCM 48kHz mono via pcm_feed_fn Callback (für Decoder)
 *   2) IQ-Float-Samples via rtl_iq_pop/rtl_iq_wait (für FFT/Spektrum)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <pthread.h>
#include <rtl-sdr.h>

#include "config.h"
#include "rtl_source.h"

/* ── Interne Zustandsvariablen ────────────────────────────────────────── */
static rtlsdr_dev_t *g_dev       = NULL;
static volatile int  g_running   = 0;
static volatile int  g_iq_done   = 0;

/* PCM-Callback */
static pcm_feed_fn   g_pcm_cb    = NULL;
static void         *g_pcm_ctx   = NULL;

/* FM-Demodulations-Zustand */
static float g_prev_i    = 0.0f;
static float g_prev_q    = 0.0f;
static float g_decim_acc = 0.0f;
static int   g_decim_n   = 0;

/* Ausstehender Frequenzwechsel (0 = kein Wechsel) – wird im Callback gesetzt */
static volatile uint32_t g_pending_freq = 0;

/* ── IQ-Ringpuffer ────────────────────────────────────────────────────── */
#define IQ_MASK  (IQ_RING_SIZE - 1)

static float g_iq_i[IQ_RING_SIZE];
static float g_iq_q[IQ_RING_SIZE];
static volatile int g_iq_write = 0;
static volatile int g_iq_read  = 0;

static pthread_mutex_t g_iq_mtx  = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_iq_cond = PTHREAD_COND_INITIALIZER;

/* ── RTL-SDR Async-Callback ───────────────────────────────────────────── */
static void rtl_callback(unsigned char *buf, uint32_t len, void *ctx)
{
    (void)ctx;
    if (!g_running) return;

    /* Frequenzwechsel im Callback-Thread ausführen (vermeidet USB-Race) */
    uint32_t new_freq = g_pending_freq;
    if (new_freq) {
        g_pending_freq = 0;
        rtlsdr_set_center_freq(g_dev, new_freq);
        /* Demod-Zustand zurücksetzen, IQ-Puffer leeren */
        g_prev_i = g_prev_q = g_decim_acc = 0.0f;
        g_decim_n = 0;
        pthread_mutex_lock(&g_iq_mtx);
        g_iq_read = g_iq_write;
        pthread_mutex_unlock(&g_iq_mtx);
        return;  /* diesen Puffer verwerfen – er kommt von der alten Frequenz */
    }

    uint32_t n_samples = len / 2;

    /* PCM-Zwischenpuffer (maximal len/2 / DECIM_FACTOR + 1 Samples) */
    int pcm_max = (int)(n_samples / DECIM_FACTOR) + 2;
    int16_t *pcm_buf = (int16_t *)alloca(pcm_max * sizeof(int16_t));
    int pcm_n = 0;

    pthread_mutex_lock(&g_iq_mtx);

    for (uint32_t k = 0; k < n_samples; k++) {
        /* Rohbytes → float [-1, 1] */
        float fi = ((float)buf[k * 2]     - 127.5f) / 127.5f;
        float fq = ((float)buf[k * 2 + 1] - 127.5f) / 127.5f;

        /* IQ in Ringpuffer schreiben */
        int wr = (g_iq_write + 1) & IQ_MASK;
        if (wr != g_iq_read) {            /* kein Overflow → schreiben */
            g_iq_i[g_iq_write] = fi;
            g_iq_q[g_iq_write] = fq;
            g_iq_write = wr;
        }

        /* FM-Demodulation: Phasendifferenz */
        float re  =  fi * g_prev_i + fq * g_prev_q;
        float im  =  fq * g_prev_i - fi * g_prev_q;
        float dem = atan2f(im, re);

        g_prev_i = fi;
        g_prev_q = fq;

        /* Dezimierung */
        g_decim_acc += dem;
        g_decim_n++;
        if (g_decim_n >= (int)DECIM_FACTOR) {
            float avg  = g_decim_acc / (float)DECIM_FACTOR;
            int16_t s  = (int16_t)(avg * (32767.0f / (float)M_PI));
            if (pcm_n < pcm_max)
                pcm_buf[pcm_n++] = s;
            g_decim_acc = 0.0f;
            g_decim_n   = 0;
        }
    }

    pthread_cond_broadcast(&g_iq_cond);
    pthread_mutex_unlock(&g_iq_mtx);

    /* PCM-Callback außerhalb des Locks aufrufen */
    if (g_pcm_cb && pcm_n > 0)
        g_pcm_cb(pcm_buf, pcm_n, g_pcm_ctx);
}

/* ── Öffentliche API ─────────────────────────────────────────────────── */

int rtl_source_open(int dev_idx, uint32_t freq_hz, int gain_tenths, int ppm)
{
    if (rtlsdr_open(&g_dev, (uint32_t)dev_idx) < 0) {
        fprintf(stderr, "[rtl] rtlsdr_open() fehlgeschlagen\n");
        return -1;
    }
    rtlsdr_set_sample_rate(g_dev, SAMPLE_RATE);
    rtlsdr_set_center_freq(g_dev, freq_hz);
    rtlsdr_set_tuner_gain_mode(g_dev, gain_tenths > 0 ? 1 : 0);
    if (gain_tenths > 0)
        rtlsdr_set_tuner_gain(g_dev, gain_tenths);
    if (ppm != 0)
        rtlsdr_set_freq_correction(g_dev, ppm);
    rtlsdr_reset_buffer(g_dev);
    return 0;
}

void rtl_source_run(pcm_feed_fn cb, void *ctx)
{
    g_pcm_cb  = cb;
    g_pcm_ctx = ctx;
    g_running = 1;
    /* Blockiert bis rtl_source_stop() */
    rtlsdr_read_async(g_dev, rtl_callback, NULL, 0, 0);
    g_running = 0;
}

void rtl_source_stop(void)
{
    g_running = 0;
    if (g_dev)
        rtlsdr_cancel_async(g_dev);
    /* IQ-Warter aufwecken */
    pthread_mutex_lock(&g_iq_mtx);
    g_iq_done = 1;
    pthread_cond_broadcast(&g_iq_cond);
    pthread_mutex_unlock(&g_iq_mtx);
}

void rtl_source_close(void)
{
    if (g_dev) {
        rtlsdr_close(g_dev);
        g_dev = NULL;
    }
}

/* Gibt bis zu max IQ-Sample-Paare zurück; liefert tatsächliche Anzahl */
int rtl_iq_pop(float *i_buf, float *q_buf, int max)
{
    int count = 0;
    pthread_mutex_lock(&g_iq_mtx);
    while (count < max && g_iq_read != g_iq_write) {
        i_buf[count] = g_iq_i[g_iq_read];
        q_buf[count] = g_iq_q[g_iq_read];
        g_iq_read = (g_iq_read + 1) & IQ_MASK;
        count++;
    }
    pthread_mutex_unlock(&g_iq_mtx);
    return count;
}

/* Wartet bis mindestens 'need' IQ-Sample-Paare verfügbar; gibt 1 zurück
 * wenn genug Daten da, 0 wenn Abbruch signalisiert wurde */
int rtl_iq_wait(int need)
{
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_nsec += 100000000L;  /* 100 ms Timeout */
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    pthread_mutex_lock(&g_iq_mtx);
    while (!g_iq_done) {
        int avail = (g_iq_write - g_iq_read + IQ_RING_SIZE) & IQ_MASK;
        if (avail >= need) {
            pthread_mutex_unlock(&g_iq_mtx);
            return 1;
        }
        int rc = pthread_cond_timedwait(&g_iq_cond, &g_iq_mtx, &deadline);
        if (rc != 0) break;  /* Timeout – Kontrolle an Hauptschleife zurückgeben */
    }
    pthread_mutex_unlock(&g_iq_mtx);
    return 0;
}

void rtl_iq_set_done(void)
{
    pthread_mutex_lock(&g_iq_mtx);
    g_iq_done = 1;
    pthread_cond_broadcast(&g_iq_cond);
    pthread_mutex_unlock(&g_iq_mtx);
}

/* Setzt pending-Frequenz – der Callback führt den eigentlichen Wechsel durch */
int rtl_source_set_freq(uint32_t freq_hz)
{
    if (!g_dev) return -1;
    g_pending_freq = freq_hz;
    return 0;
}

void rtl_source_reset_demod(void)
{
    /* Nur als Fallback – normalerweise erledigt der Callback das Reset */
    g_prev_i    = 0.0f;
    g_prev_q    = 0.0f;
    g_decim_acc = 0.0f;
    g_decim_n   = 0;
}

void rtl_iq_flush(void)
{
    pthread_mutex_lock(&g_iq_mtx);
    g_iq_read = g_iq_write;
    pthread_mutex_unlock(&g_iq_mtx);
}
