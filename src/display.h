#pragma once
#include <stdint.h>
#include "sonde.h"

int  display_init(void);
void display_push_spectrum(const float *spec_db);
void display_render(uint32_t center_hz, int gain,
                    const SondeData *sonde, float peak_hz, float peak_db,
                    int scan_locked, int scan_idx, int scan_count);
int  display_poll_quit(void);
void display_close(void);
