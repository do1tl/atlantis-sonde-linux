#pragma once
/* ── AtlantisOS-Sonde – RS41-Decoder Interface ───────────────────────── */
#include <stdint.h>
#include "sonde.h"

typedef void (*sonde_cb_t)(const SondeData *data);

void decode_rs41_set_callback(sonde_cb_t cb);
void decode_rs41_frame(const uint8_t *frame, int len);
