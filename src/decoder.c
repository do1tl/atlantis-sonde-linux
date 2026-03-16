/* decoder.c – RS41-Frame-Dekodierung
 *
 * Frame-Layout (320 Bytes Standard):
 *   [0x00..0x07]  Präambel  0xAA×8        (nicht gescrambled)
 *   [0x08..0x0B]  Sync      10 B6 CA 11   (nicht gescrambled)
 *   [0x0C..0x33]  Reed-Solomon-Parität 40B (nicht gescrambled)
 *   [0x34..0x13F] Nutzlast 268 B          (XOR-gescrambled)
 *
 * Nach XOR-Descrambling startet bei 0x34 eine Kette aus Sub-Frames:
 *   [type:1][len:1][data:len][crc16:2]
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>
#include "decoder.h"
#include "sonde.h"

/* ── Callback ────────────────────────────────────────────────────────── */
static sonde_cb_t g_sonde_cb = NULL;

void decode_rs41_set_callback(sonde_cb_t cb)
{
    g_sonde_cb = cb;
}

/* ── XOR-Scrambling-Maske (64 Bytes, wiederkehrend) ────────────────── */
static const uint8_t XOR_MASK[64] = {
    0x96,0x83,0x3E,0x51,0xB1,0x49,0x08,0x98,
    0x32,0x05,0x59,0x0E,0xF9,0x44,0xC6,0x26,
    0x21,0x60,0xC2,0xEA,0x79,0x5D,0x6D,0xA1,
    0x54,0x69,0x47,0x0C,0xDC,0xE8,0x5C,0xF1,
    0xF7,0x76,0x82,0x7F,0x07,0x99,0xA2,0x2C,
    0x93,0x7C,0x30,0x63,0xF5,0x10,0x2E,0x61,
    0xD0,0x3B,0x58,0xAF,0x86,0x14,0x23,0x38,
    0xD9,0xC3,0x5F,0x3B,0x29,0xA1,0xE0,0xEB
};

#define PAYLOAD_OFFSET  0x34  /* 52 */
#define PAYLOAD_LEN     268

/* ── CRC-16/CCITT ───────────────────────────────────────────────────── */
static uint16_t crc16(const uint8_t *data, int len) {
    uint16_t crc = 0xFFFF;
    for (int i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int b = 0; b < 8; b++)
            crc = (crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1;
    }
    return crc;
}

/* ── WGS84-ECEF → LLA (Bowring-Iteration) ──────────────────────────── */
#define WGS84_A   6378137.0
#define WGS84_E2  6.69437999014e-3

static void ecef_to_lla(double x, double y, double z,
                         double *lat, double *lon, double *alt) {
    *lon = atan2(y, x) * 180.0 / M_PI;
    double p = sqrt(x*x + y*y);
    double la = atan2(z, p * (1.0 - WGS84_E2));
    for (int i = 0; i < 10; i++) {
        double sl = sin(la);
        double N  = WGS84_A / sqrt(1.0 - WGS84_E2 * sl * sl);
        la = atan2(z + WGS84_E2 * N * sl, p);
    }
    double sl = sin(la);
    double N  = WGS84_A / sqrt(1.0 - WGS84_E2 * sl * sl);
    *alt = p / cos(la) - N;
    *lat = la * 180.0 / M_PI;
}

/* ── Hilfsfunktionen zum Lesen aus Byte-Arrays ─────────────────────── */
static inline uint16_t u16le(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}
static inline uint32_t u32le(const uint8_t *p) {
    return (uint32_t)(p[0] | (p[1]<<8) | (p[2]<<16) | (p[3]<<24));
}
static inline int32_t i32le(const uint8_t *p) {
    return (int32_t)u32le(p);
}
static inline int16_t i16le(const uint8_t *p) {
    return (int16_t)u16le(p);
}

/* ── Sub-Frame-Parser ───────────────────────────────────────────────── */

typedef struct {
    int      valid;
    uint16_t frame_num;
    char     serial[9];   /* 8 Zeichen + \0 */
    uint16_t bat_mv;      /* Batterie in mV */
} rs41_status_t;

typedef struct {
    int    valid;
    double lat, lon, alt; /* Grad, Grad, Meter */
    float  vel_h;         /* Horizontalgeschwindigkeit m/s */
    float  vel_v;         /* Vertikalgeschwindigkeit m/s */
    float  heading;       /* Kurs Grad */
    uint8_t num_sv;
} rs41_gps_t;

/* Status-Block 0x79 */
static void parse_status(const uint8_t *d, int len, rs41_status_t *s) {
    if (len < 21) return;
    s->frame_num = u16le(d + 0);
    /* Seriennummer: 8 ASCII-Bytes ab Offset 9 */
    memcpy(s->serial, d + 9, 8);
    s->serial[8] = '\0';
    /* Batteriespannung: 2 Bytes ab Offset 17, Einheit unklar – vermutlich mV/10 → ×10 */
    s->bat_mv = (uint16_t)(u16le(d + 17) * 10);
    s->valid  = 1;
}

/* GPS-Block 0x7C */
static void parse_gps(const uint8_t *d, int len, rs41_gps_t *g) {
    if (len < 21) return;
    /* Byte 0-1: GPS-Woche, 2-5: TOW in ms – für LLA nicht nötig */
    int32_t ex = i32le(d + 6);   /* ECEF X [cm] */
    int32_t ey = i32le(d + 10);  /* ECEF Y [cm] */
    int32_t ez = i32le(d + 14);  /* ECEF Z [cm] */
    int16_t vx = i16le(d + 18);  /* vX [cm/s] */
    int16_t vy = i16le(d + 20);  /* vY [cm/s] */
    int16_t vz = i16le(d + 22);  /* vZ [cm/s] */

    ecef_to_lla(ex / 100.0, ey / 100.0, ez / 100.0,
                &g->lat, &g->lon, &g->alt);

    /* Horizontalgeschwindigkeit aus ECEF-Geschwindigkeiten:
     * Erst ECEF→ENU-Umrechnung, dann Horizontalbetrag */
    double lat_r = g->lat * M_PI / 180.0;
    double lon_r = g->lon * M_PI / 180.0;
    double sl = sin(lat_r), cl = cos(lat_r);
    double so = sin(lon_r), co = cos(lon_r);
    /* ENU-Geschwindigkeiten */
    double ve = -so * vx/100.0 + co * vy/100.0;
    double vn = -sl*co * vx/100.0 - sl*so * vy/100.0 + cl * vz/100.0;
    double vu =  cl*co * vx/100.0 + cl*so * vy/100.0 + sl * vz/100.0;

    g->vel_h   = (float)sqrt(ve*ve + vn*vn);
    g->vel_v   = (float)vu;
    g->heading = (float)(atan2(ve, vn) * 180.0 / M_PI);
    if (g->heading < 0) g->heading += 360.0f;

    if (len >= 28)
        g->num_sv = d[27];
    g->valid = 1;
}

/* ── Haupt-Einstiegspunkt ───────────────────────────────────────────── */
void decode_rs41_frame(const uint8_t *frame, int frame_len) {
    if (frame_len < PAYLOAD_OFFSET + 4) return;

    /* XOR-Descrambling der Nutzlast */
    uint8_t payload[PAYLOAD_LEN];
    int plen = frame_len - PAYLOAD_OFFSET;
    if (plen > PAYLOAD_LEN) plen = PAYLOAD_LEN;
    for (int i = 0; i < plen; i++)
        payload[i] = frame[PAYLOAD_OFFSET + i] ^ XOR_MASK[i & 63];

    /* Sub-Frames iterieren */
    rs41_status_t st = {0};
    rs41_gps_t    gp = {0};

    int pos = 0;
    while (pos + 4 <= plen) {
        uint8_t type = payload[pos];
        uint8_t len  = payload[pos + 1];

        if (type == 0x00 || type == 0xFF) break; /* Padding */
        if (pos + 2 + len + 2 > plen)    break; /* Rahmen zu kurz */

        const uint8_t *data = payload + pos + 2;
        uint16_t crc_got    = u16le(payload + pos + 2 + len);
        uint16_t crc_exp    = crc16(data, len);  /* RS41: CRC nur über data, nicht type+len */

        if (crc_got == crc_exp) {
            switch (type) {
                case 0x79: parse_status(data, len, &st); break;
                case 0x7C: parse_gps(data, len, &gp);   break;
                default:   break;
            }
        }
        pos += 2 + len + 2;
    }

    /* Nur ausgeben wenn mindestens GPS oder Status gültig */
    if (!gp.valid && !st.valid) return;

    /* SondeData befüllen und Callback aufrufen (wenn gesetzt) */
    if (g_sonde_cb) {
        SondeData sd;
        memset(&sd, 0, sizeof(sd));

        if (st.valid) {
            strncpy(sd.serial, st.serial, sizeof(sd.serial) - 1);
            sd.frame  = (int)st.frame_num;
            sd.bat_mv = (int)st.bat_mv;
        }
        if (gp.valid) {
            sd.lat      = (float)gp.lat;
            sd.lon      = (float)gp.lon;
            sd.alt_m    = (float)gp.alt;
            sd.vel_h_ms = gp.vel_h;
            sd.vel_v_ms = gp.vel_v;
            sd.heading  = gp.heading;
            sd.sats     = (int)gp.num_sv;
        }
        sd.valid     = 1;
        sd.timestamp = (long)time(NULL);

        g_sonde_cb(&sd);
    }

    /* JSON-Ausgabe auf stdout */
    printf("{");
    if (st.valid) {
        printf("\"serial\":\"%s\","
               "\"frame\":%u,"
               "\"bat_mv\":%u,",
               st.serial, st.frame_num, st.bat_mv);
    }
    if (gp.valid) {
        printf("\"lat\":%.6f,"
               "\"lon\":%.6f,"
               "\"alt_m\":%.1f,"
               "\"vel_h_ms\":%.2f,"
               "\"vel_v_ms\":%.2f,"
               "\"heading\":%.1f,"
               "\"sats\":%u",
               gp.lat, gp.lon, gp.alt,
               gp.vel_h, gp.vel_v, gp.heading,
               gp.num_sv);
    }
    printf("}\n");
    fflush(stdout);
}
