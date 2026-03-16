#pragma once
/* ── AtlantisOS-Sonde Linux – Konfiguration ───────────────────────── */

/* RTL-SDR */
#define CENTER_FREQ_DEFAULT  403000000UL
#define SAMPLE_RATE          2400000U      /* 50 × 48000 */
#define DECIM_FACTOR         50U
#define AUDIO_RATE           48000U

/* FFT */
#define FFT_SIZE             2048

/* dB-Bereich */
#define DB_MIN               (-70.0f)
#define DB_MAX               (-20.0f)

/* TUI-Layout */
#define SPEC_ROWS            14            /* Spektrum-Höhe in Terminalzeilen */
#define SONDE_ROWS           4             /* Sondeninfo unten */
#define WF_MAX_ROWS          200           /* Wasserfall-Puffer (Zeilen) */
#define WF_COLS              512           /* Wasserfall interne Auflösung */

/* IQ-Ringpuffer */
#define IQ_RING_SIZE         65536

/* Frequency Scan */
#define SCAN_DWELL_MS        2000
#define LOCK_TIMEOUT_S       10
