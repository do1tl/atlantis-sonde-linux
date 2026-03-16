#pragma once
/* ── AtlantisOS-Sonde – Gemeinsame Sondendaten-Struktur ─────────────── */

typedef struct {
    char  serial[16];
    int   frame;
    float lat, lon, alt_m;
    float vel_h_ms, vel_v_ms, heading;
    int   sats, bat_mv;
    int   valid;      /* 0 = nein, 1 = ja */
    long  timestamp;
} SondeData;
