/* display.c – ncurses TUI für AtlantisOS-Sonde Linux
 *
 * Layout (adaptive Terminalgröße):
 *   Zeile 0:                Statusleiste
 *   Zeilen 1..SPEC_ROWS:    Spektrum (Balkendiagramm, farbig)
 *   Zeile SPEC_ROWS+1:      Frequenzskala
 *   Zeilen SPEC_ROWS+2..:   Wasserfall (farbige Hintergrundblöcke)
 *   Letzte SONDE_ROWS:      Sondeninfo-Panel
 *
 * Beenden: 'q' oder Ctrl+C
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ncurses.h>

#include "config.h"
#include "display.h"
#include "sonde.h"

/* ── Farb-Paar-IDs ──────────────────────────────────────────────────── */
#define CP_TEXT      1   /* White / Black         – normaler Text */
#define CP_STATUS    2   /* Cyan / Black          – Statusleiste */
#define CP_LOCK      3   /* Green / Black         – Lock / GPS */
#define CP_PEAK_FG   4   /* Magenta / Black       – Peak-Marker */
#define CP_WARN      5   /* Yellow / Black        – Warnung */
#define CP_ERR       6   /* Red / Black           – Fehler */

/* Spektrum-Balkenfarben (Space mit farbigem Hintergrund) */
#define CP_S_LOW     11  /* Blue   background */
#define CP_S_MED     12  /* Cyan   background */
#define CP_S_HIGH    13  /* Green  background */
#define CP_S_VHI     14  /* Yellow background */
#define CP_S_TOP     15  /* Red    background */
#define CP_S_EMPTY   16  /* Black  background (kein Signal) */

/* Wasserfall-Farben (Space mit farbigem Hintergrund) */
#define CP_W_0       21  /* Black  background (min) */
#define CP_W_1       22  /* Blue   background */
#define CP_W_2       23  /* Cyan   background */
#define CP_W_3       24  /* Green  background */
#define CP_W_4       25  /* Yellow background */
#define CP_W_5       26  /* Red    background */
#define CP_W_6       27  /* White  background (max) */

/* ── Wasserfall-Puffer ──────────────────────────────────────────────── */
static float g_wf_buf[WF_MAX_ROWS][WF_COLS];
static int   g_wf_row   = 0;
static int   g_wf_count = 0;

/* Letztes Spektrum für Rendering */
static float g_spec_db[FFT_SIZE];
static int   g_spec_ready = 0;

/* ── Hilfsfunktionen ─────────────────────────────────────────────────── */

static int db_to_spec_pair(float norm_pos)
{
    /* norm_pos: 0.0 = Balken-Boden, 1.0 = Balken-Spitze */
    if (norm_pos < 0.35f) return CP_S_LOW;
    if (norm_pos < 0.55f) return CP_S_MED;
    if (norm_pos < 0.72f) return CP_S_HIGH;
    if (norm_pos < 0.88f) return CP_S_VHI;
    return CP_S_TOP;
}

static int db_to_wf_pair(float db)
{
    float t = (db - DB_MIN) / (DB_MAX - DB_MIN);
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    if (t < 0.15f) return CP_W_0;
    if (t < 0.30f) return CP_W_1;
    if (t < 0.45f) return CP_W_2;
    if (t < 0.60f) return CP_W_3;
    if (t < 0.75f) return CP_W_4;
    if (t < 0.90f) return CP_W_5;
    return CP_W_6;
}

/* ── Öffentliche API ─────────────────────────────────────────────────── */

int display_init(void)
{
    initscr();
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    nodelay(stdscr, TRUE);   /* getch() blockiert nicht */
    curs_set(0);             /* Cursor verstecken */

    if (!has_colors()) {
        endwin();
        fprintf(stderr, "[display] Terminal unterstützt keine Farben.\n");
        return -1;
    }

    start_color();
    use_default_colors();

    /* Vordergrund-Farben */
    init_pair(CP_TEXT,    COLOR_WHITE,   COLOR_BLACK);
    init_pair(CP_STATUS,  COLOR_CYAN,    COLOR_BLACK);
    init_pair(CP_LOCK,    COLOR_GREEN,   COLOR_BLACK);
    init_pair(CP_PEAK_FG, COLOR_MAGENTA, COLOR_BLACK);
    init_pair(CP_WARN,    COLOR_YELLOW,  COLOR_BLACK);
    init_pair(CP_ERR,     COLOR_RED,     COLOR_BLACK);

    /* Spektrum-Balken */
    init_pair(CP_S_LOW,   COLOR_BLACK, COLOR_BLUE);
    init_pair(CP_S_MED,   COLOR_BLACK, COLOR_CYAN);
    init_pair(CP_S_HIGH,  COLOR_BLACK, COLOR_GREEN);
    init_pair(CP_S_VHI,   COLOR_BLACK, COLOR_YELLOW);
    init_pair(CP_S_TOP,   COLOR_BLACK, COLOR_RED);
    init_pair(CP_S_EMPTY, COLOR_BLACK, COLOR_BLACK);

    /* Wasserfall */
    init_pair(CP_W_0, COLOR_BLACK, COLOR_BLACK);
    init_pair(CP_W_1, COLOR_BLACK, COLOR_BLUE);
    init_pair(CP_W_2, COLOR_BLACK, COLOR_CYAN);
    init_pair(CP_W_3, COLOR_BLACK, COLOR_GREEN);
    init_pair(CP_W_4, COLOR_BLACK, COLOR_YELLOW);
    init_pair(CP_W_5, COLOR_BLACK, COLOR_RED);
    init_pair(CP_W_6, COLOR_BLACK, COLOR_WHITE);

    memset(g_spec_db, 0, sizeof(g_spec_db));
    memset(g_wf_buf,  0, sizeof(g_wf_buf));

    return 0;
}

void display_push_spectrum(const float *spec_db)
{
    memcpy(g_spec_db, spec_db, sizeof(float) * FFT_SIZE);
    g_spec_ready = 1;

    /* Spektrum in Wasserfall-Puffer downsamplen */
    for (int col = 0; col < WF_COLS; col++) {
        int bin = col * FFT_SIZE / WF_COLS;
        g_wf_buf[g_wf_row][col] = spec_db[bin];
    }
    g_wf_row = (g_wf_row + 1) % WF_MAX_ROWS;
    if (g_wf_count < WF_MAX_ROWS) g_wf_count++;
}

void display_render(uint32_t center_hz, int gain,
                    const SondeData *sonde, float peak_hz, float peak_db,
                    int scan_locked, int scan_idx, int scan_count)
{
    int rows = LINES;
    int cols = COLS;

    /* Mindest-Terminalgröße prüfen */
    if (rows < SPEC_ROWS + SONDE_ROWS + 4 || cols < 40) {
        clear();
        mvprintw(0, 0, "Terminal zu klein! Bitte vergroessern.");
        refresh();
        return;
    }

    /* Layout-Positionen */
    int spec_start = 1;
    int spec_end   = spec_start + SPEC_ROWS;   /* exklusiv */
    int scale_y    = spec_end;
    int wf_start   = scale_y + 1;
    int sonde_y    = rows - SONDE_ROWS;
    int wf_end     = sonde_y;

    /* ── 0. Statusleiste ────────────────────────────────────────────── */
    attron(COLOR_PAIR(scan_locked ? CP_LOCK : CP_STATUS) | A_BOLD);
    move(0, 0);
    clrtoeol();
    double bw_khz = SAMPLE_RATE / 2000.0;
    if (scan_locked) {
        mvprintw(0, 1, "[LOCK]  %.3f MHz  BW:+/-%.0fkHz  Gain:%d dB",
                 center_hz / 1e6, bw_khz, gain / 10);
    } else {
        mvprintw(0, 1, "[SCAN %d/%d]  %.3f MHz  BW:+/-%.0fkHz  Gain:%d dB",
                 scan_idx + 1, scan_count,
                 center_hz / 1e6, bw_khz, gain / 10);
    }
    /* Hilfetaste rechts */
    attron(COLOR_PAIR(CP_TEXT));
    mvprintw(0, cols - 10, "  [q] quit");
    attroff(A_BOLD | COLOR_PAIR(CP_TEXT));

    /* ── 1. Spektrum ────────────────────────────────────────────────── */
    if (g_spec_ready) {
        /* Peak-Position berechnen */
        float offset_hz = peak_hz - (float)center_hz;
        float rel       = offset_hz / (float)SAMPLE_RATE + 0.5f;
        int   peak_x    = (int)(rel * cols);

        for (int x = 0; x < cols; x++) {
            int   bin  = x * FFT_SIZE / cols;
            float db   = g_spec_db[bin];
            float norm = (db - DB_MIN) / (DB_MAX - DB_MIN);
            if (norm < 0.0f) norm = 0.0f;
            if (norm > 1.0f) norm = 1.0f;
            int bar_h = (int)(norm * SPEC_ROWS);

            for (int row = 0; row < SPEC_ROWS; row++) {
                int y = spec_end - 1 - row;
                if (x == peak_x) {
                    /* Peak-Marker: senkrechte Linie */
                    attron(COLOR_PAIR(CP_PEAK_FG) | A_BOLD);
                    mvaddch(y, x, '|');
                    attroff(COLOR_PAIR(CP_PEAK_FG) | A_BOLD);
                } else if (row < bar_h) {
                    float pos = (float)row / SPEC_ROWS;
                    attron(COLOR_PAIR(db_to_spec_pair(pos)));
                    mvaddch(y, x, ' ');
                    attroff(COLOR_PAIR(db_to_spec_pair(pos)));
                } else {
                    attron(COLOR_PAIR(CP_S_EMPTY));
                    mvaddch(y, x, ' ');
                    attroff(COLOR_PAIR(CP_S_EMPTY));
                }
            }
        }

        /* Peak-Frequenz-Label */
        if (peak_x >= 0 && peak_x < cols - 12) {
            char pbuf[20];
            snprintf(pbuf, sizeof(pbuf), "%.3fMHz", peak_hz / 1e6f);
            attron(COLOR_PAIR(CP_PEAK_FG));
            mvprintw(spec_start, peak_x + 1, "%s", pbuf);
            attroff(COLOR_PAIR(CP_PEAK_FG));
        }
    }

    /* ── 2. Frequenzskala ───────────────────────────────────────────── */
    attron(COLOR_PAIR(CP_STATUS));
    move(scale_y, 0);
    clrtoeol();
    const char *labels[] = { "-1.2M", "-0.6M", "0", "+0.6M", "+1.2M" };
    for (int i = 0; i < 5; i++) {
        int x = i * (cols - 1) / 4;
        mvprintw(scale_y, x, "%s", labels[i]);
    }
    attroff(COLOR_PAIR(CP_STATUS));

    /* ── 3. Wasserfall ──────────────────────────────────────────────── */
    int wf_rows = wf_end - wf_start;
    if (wf_rows > 0) {
        for (int row = 0; row < wf_rows; row++) {
            if (row >= g_wf_count) {
                /* Kein Datenpuffer → schwarz */
                attron(COLOR_PAIR(CP_W_0));
                move(wf_start + row, 0);
                for (int x = 0; x < cols; x++) mvaddch(wf_start + row, x, ' ');
                attroff(COLOR_PAIR(CP_W_0));
                continue;
            }
            int buf_idx = (g_wf_row - 1 - row + WF_MAX_ROWS) % WF_MAX_ROWS;
            for (int x = 0; x < cols; x++) {
                int wf_col = x * WF_COLS / cols;
                float db   = g_wf_buf[buf_idx][wf_col];
                int pair   = db_to_wf_pair(db);
                attron(COLOR_PAIR(pair));
                mvaddch(wf_start + row, x, ' ');
                attroff(COLOR_PAIR(pair));
            }
        }
    }

    /* ── 4. Trennlinie ──────────────────────────────────────────────── */
    attron(COLOR_PAIR(CP_STATUS));
    move(sonde_y, 0);
    for (int x = 0; x < cols; x++) mvaddch(sonde_y, x, ACS_HLINE);
    attroff(COLOR_PAIR(CP_STATUS));

    /* ── 5. Sondeninfo ──────────────────────────────────────────────── */
    /* Zeilen sonde_y+1 .. sonde_y+SONDE_ROWS-1 löschen */
    for (int y = sonde_y + 1; y < rows; y++) { move(y, 0); clrtoeol(); }

    if (sonde && sonde->valid) {
        attron(COLOR_PAIR(CP_STATUS) | A_BOLD);
        mvprintw(sonde_y + 1, 1, "SONDE: %-8s | Frame: %-5d | Bat: %dmV",
                 sonde->serial, sonde->frame, sonde->bat_mv);
        attroff(A_BOLD);

        attron(COLOR_PAIR(CP_TEXT));
        char ns = sonde->lat >= 0 ? 'N' : 'S';
        char ew = sonde->lon >= 0 ? 'E' : 'W';
        mvprintw(sonde_y + 2, 1, "GPS: %.4f%c  %.4f%c | ALT: %.0fm",
                 fabsf(sonde->lat), ns, fabsf(sonde->lon), ew, sonde->alt_m);
        attroff(COLOR_PAIR(CP_TEXT));

        attron(COLOR_PAIR(CP_LOCK));
        mvprintw(sonde_y + 3, 1, "Speed: %.1fm/s  vV:%.1fm/s | Kurs: %.0f  | SVs: %d",
                 sonde->vel_h_ms, sonde->vel_v_ms, sonde->heading, sonde->sats);
        attroff(COLOR_PAIR(CP_LOCK));
    } else {
        if (scan_locked) {
            attron(COLOR_PAIR(CP_LOCK) | A_BOLD);
            mvprintw(sonde_y + 1, 1, "SIGNAL GEFUNDEN - WARTE AUF FRAME...");
            attroff(A_BOLD | COLOR_PAIR(CP_LOCK));
        } else {
            attron(COLOR_PAIR(CP_STATUS));
            mvprintw(sonde_y + 1, 1, "SCANNING...  %.3f MHz  (%d/%d)",
                     center_hz / 1e6f, scan_idx + 1, scan_count);
            attroff(COLOR_PAIR(CP_STATUS));
        }
        attron(COLOR_PAIR(CP_PEAK_FG));
        mvprintw(sonde_y + 2, 1, "PEAK: %.3f MHz  (%.1f dB)",
                 peak_hz / 1e6f, peak_db);
        attroff(COLOR_PAIR(CP_PEAK_FG));
    }

    refresh();
}

int display_poll_quit(void)
{
    int ch = getch();
    return (ch == 'q' || ch == 'Q' || ch == 27 /* ESC */);
}

void display_close(void)
{
    endwin();
}
