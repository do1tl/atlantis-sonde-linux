/* main.c – AtlantisOS-Sonde Linux
 *
 * Identische Logik zum RPi-Original (Scan, Decoder, RTL),
 * aber mit ncurses TUI statt SDL2.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>
#include <pthread.h>
#include <time.h>
#include <sys/time.h>

#include "config.h"
#include "sonde.h"
#include "rtl_source.h"
#include "fft.h"
#include "decoder.h"
#include "display.h"

/* ── Scan-Frequenzliste (400–406 MHz, lückenlos) ─────────────────── */
static const uint32_t SCAN_FREQS[] = {
    400500000, 402000000, 403500000, 405000000
};
#define SCAN_FREQ_COUNT  (int)(sizeof(SCAN_FREQS) / sizeof(SCAN_FREQS[0]))

/* ── Globaler Zustand ────────────────────────────────────────────── */
static volatile int    g_done        = 0;
static uint32_t        g_center_freq = CENTER_FREQ_DEFAULT;
static int             g_gain        = 400;
static int             g_dev_idx     = 0;
static int             g_ppm         = 0;

static SondeData       g_sonde;
static pthread_mutex_t g_sonde_mtx = PTHREAD_MUTEX_INITIALIZER;

/* ── Scan-State ──────────────────────────────────────────────────── */
static volatile int    g_scan_locked  = 0;
static volatile int    g_scan_idx     = 0;
static volatile time_t g_last_frame_t = 0;
static struct timespec g_dwell_start;

static long millis_since(const struct timespec *ts)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (now.tv_sec - ts->tv_sec) * 1000L +
           (now.tv_nsec - ts->tv_nsec) / 1000000L;
}

/* ── Decoder-Ring-Buffer ─────────────────────────────────────────── */
#define RING_SIZE  65536
#define RING_MASK  (RING_SIZE - 1)
#define BAUD       4800
#define SPB        (AUDIO_RATE / BAUD)
#define FRAME_BYTES 320

static int16_t         g_ring[RING_SIZE];
static volatile int    g_ring_wr = 0;
static volatile int    g_ring_rd = 0;
static pthread_mutex_t g_ring_mtx  = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_ring_cond = PTHREAD_COND_INITIALIZER;

static void pcm_feed(const int16_t *pcm, int n, void *ctx)
{
    (void)ctx;
    pthread_mutex_lock(&g_ring_mtx);
    for (int i = 0; i < n; i++) {
        int next = (g_ring_wr + 1) & RING_MASK;
        if (next != g_ring_rd) {
            g_ring[g_ring_wr] = pcm[i];
            g_ring_wr = next;
        }
    }
    pthread_cond_signal(&g_ring_cond);
    pthread_mutex_unlock(&g_ring_mtx);
}

static void sonde_callback(const SondeData *data)
{
    pthread_mutex_lock(&g_sonde_mtx);
    g_sonde = *data;
    pthread_mutex_unlock(&g_sonde_mtx);
    g_last_frame_t = time(NULL);
    g_scan_locked  = 1;
}

/* ── Decoder-Thread ──────────────────────────────────────────────── */
static void *decoder_thread(void *arg)
{
    (void)arg;

    int      synced   = 0;
    const uint8_t SYNC[4]  = { 0x10, 0xB6, 0xCA, 0x11 };
    const uint8_t PREAM[8] = { 0xAA, 0xAA, 0xAA, 0xAA,
                                0xAA, 0xAA, 0xAA, 0xAA };

    int32_t  integ    = 0;
    int      integ_n  = 0;
    uint8_t  byte_buf = 0;
    int      byte_bit = 0;

    uint8_t  fbuf[FRAME_BYTES];
    int      fbuf_n = 0;

    uint8_t  sr[12];
    int      sr_n = 0;

    while (!g_done) {
        pthread_mutex_lock(&g_ring_mtx);
        while (g_ring_rd == g_ring_wr && !g_done)
            pthread_cond_wait(&g_ring_cond, &g_ring_mtx);
        if (g_done) {
            pthread_mutex_unlock(&g_ring_mtx);
            break;
        }
        int16_t s = g_ring[g_ring_rd];
        g_ring_rd = (g_ring_rd + 1) & RING_MASK;
        pthread_mutex_unlock(&g_ring_mtx);

        integ   += (int32_t)s;
        integ_n++;

        if (integ_n >= SPB) {
            uint8_t bit = (integ > 0) ? 1 : 0;
            integ   = 0;
            integ_n = 0;

            byte_buf = (byte_buf >> 1) | (bit << 7);
            byte_bit++;

            if (byte_bit >= 8) {
                byte_bit = 0;
                uint8_t B = byte_buf;

                if (sr_n < 12) {
                    sr[sr_n++] = B;
                } else {
                    memmove(sr, sr + 1, 11);
                    sr[11] = B;
                }

                if (!synced) {
                    if (sr_n == 12) {
                        int match = 1;
                        for (int i = 0; i < 8 && match; i++)
                            if (sr[i] != PREAM[i]) match = 0;
                        for (int i = 0; i < 4 && match; i++)
                            if (sr[8 + i] != SYNC[i]) match = 0;
                        if (match) {
                            synced = 1;
                            fbuf_n = 0;
                            memcpy(fbuf, sr, 12);
                            fbuf_n = 12;
                        }
                    }
                } else {
                    if (fbuf_n < FRAME_BYTES)
                        fbuf[fbuf_n++] = B;
                    if (fbuf_n >= FRAME_BYTES) {
                        decode_rs41_frame(fbuf, FRAME_BYTES);
                        synced = 0;
                        fbuf_n = 0;
                        sr_n   = 0;
                        memset(sr, 0, sizeof(sr));
                    }
                }
            }
        }
    }
    return NULL;
}

/* ── RTL-Thread ──────────────────────────────────────────────────── */
static void *rtl_thread(void *arg)
{
    (void)arg;
    rtl_source_run(pcm_feed, NULL);
    return NULL;
}

/* ── Signal-Handler ─────────────────────────────────────────────── */
static void sig_handler(int sig)
{
    (void)sig;
    g_done = 1;
    rtl_source_stop();
    rtl_iq_set_done();
    pthread_mutex_lock(&g_ring_mtx);
    pthread_cond_broadcast(&g_ring_cond);
    pthread_mutex_unlock(&g_ring_mtx);
}

/* ── Argparse ────────────────────────────────────────────────────── */
static void print_usage(const char *prog)
{
    fprintf(stderr,
        "Verwendung: %s [-f freq_hz] [-g gain_tenths] [-d dev_idx] [-p ppm]\n"
        "  -f  Mittenfrequenz in Hz     (Standard: %lu)\n"
        "  -g  Verstaerkung in Zehntel  (Standard: 400 = 40dB; 0 = Auto)\n"
        "  -d  Geraeteindex             (Standard: 0)\n"
        "  -p  PPM-Korrektur            (Standard: 0)\n"
        "\nBeenden: q oder Ctrl+C\n",
        prog, (unsigned long)CENTER_FREQ_DEFAULT);
}

/* ── main ────────────────────────────────────────────────────────── */
int main(int argc, char *argv[])
{
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-f") && i + 1 < argc)
            g_center_freq = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "-g") && i + 1 < argc)
            g_gain = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-d") && i + 1 < argc)
            g_dev_idx = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-p") && i + 1 < argc)
            g_ppm = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            print_usage(argv[0]);
            return 0;
        }
    }

    memset(&g_sonde, 0, sizeof(g_sonde));
    signal(SIGINT,  sig_handler);
    signal(SIGTERM, sig_handler);
    clock_gettime(CLOCK_MONOTONIC, &g_dwell_start);

    if (rtl_source_open(g_dev_idx, g_center_freq, g_gain, g_ppm) < 0) {
        fprintf(stderr, "[main] RTL-SDR oeffnen fehlgeschlagen\n");
        return 1;
    }

    if (display_init() < 0) {
        fprintf(stderr, "[main] Display-Init fehlgeschlagen\n");
        rtl_source_close();
        return 1;
    }

    fft_init();
    decode_rs41_set_callback(sonde_callback);

    pthread_t t_rtl, t_dec;
    pthread_create(&t_rtl, NULL, rtl_thread,    NULL);
    pthread_create(&t_dec, NULL, decoder_thread, NULL);

    /* ── Hauptschleife ──────────────────────────────────────────── */
    float i_buf[FFT_SIZE];
    float q_buf[FFT_SIZE];
    float spec_db[FFT_SIZE];

    while (!display_poll_quit() && !g_done) {

        /* Scan-State-Machine */
        if (g_scan_locked) {
            if (time(NULL) - g_last_frame_t > LOCK_TIMEOUT_S) {
                g_scan_locked = 0;
                pthread_mutex_lock(&g_sonde_mtx);
                memset(&g_sonde, 0, sizeof(g_sonde));
                pthread_mutex_unlock(&g_sonde_mtx);
                clock_gettime(CLOCK_MONOTONIC, &g_dwell_start);
            }
        } else {
            if (millis_since(&g_dwell_start) >= SCAN_DWELL_MS) {
                g_scan_idx    = (g_scan_idx + 1) % SCAN_FREQ_COUNT;
                g_center_freq = SCAN_FREQS[g_scan_idx];
                rtl_source_set_freq(g_center_freq);
                rtl_iq_flush();
                rtl_source_reset_demod();
                pthread_mutex_lock(&g_ring_mtx);
                g_ring_rd = g_ring_wr;
                pthread_mutex_unlock(&g_ring_mtx);
                clock_gettime(CLOCK_MONOTONIC, &g_dwell_start);
            }
        }

        /* IQ → FFT → Display */
        if (rtl_iq_wait(FFT_SIZE)) {
            int n = rtl_iq_pop(i_buf, q_buf, FFT_SIZE);
            if (n == FFT_SIZE) {
                fft_process(i_buf, q_buf, spec_db);
                display_push_spectrum(spec_db);

                float peak_db  = DB_MIN;
                int   peak_bin = FFT_SIZE / 2;
                for (int i = 0; i < FFT_SIZE; i++) {
                    if (spec_db[i] > peak_db) {
                        peak_db  = spec_db[i];
                        peak_bin = i;
                    }
                }
                float peak_hz = (float)g_center_freq +
                    ((float)peak_bin - FFT_SIZE / 2.0f) *
                    ((float)SAMPLE_RATE / FFT_SIZE);

                pthread_mutex_lock(&g_sonde_mtx);
                SondeData sonde_copy = g_sonde;
                pthread_mutex_unlock(&g_sonde_mtx);

                display_render(g_center_freq, g_gain,
                               &sonde_copy, peak_hz, peak_db,
                               g_scan_locked, g_scan_idx, SCAN_FREQ_COUNT);
            }
        }
    }

    /* Aufräumen */
    g_done = 1;
    rtl_source_stop();
    rtl_iq_set_done();
    pthread_mutex_lock(&g_ring_mtx);
    pthread_cond_broadcast(&g_ring_cond);
    pthread_mutex_unlock(&g_ring_mtx);

    pthread_join(t_rtl, NULL);
    pthread_join(t_dec, NULL);

    fft_cleanup();
    display_close();
    rtl_source_close();

    printf("[main] Beendet.\n");
    return 0;
}
