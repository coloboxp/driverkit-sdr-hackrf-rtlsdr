#ifndef LIBHACKRF_DRIVERKIT_PROTOCOL_HELPERS_H
#define LIBHACKRF_DRIVERKIT_PROTOCOL_HELPERS_H

#include <stdbool.h>
#include <stdint.h>

#include "libhackrf_driverkit/driver_contract.h"

bool hackrfdk_encode_set_freq(
    uint64_t freq_hz,
    hackrfdk_set_freq_params_le_t* out_params);

bool hackrfdk_encode_set_sample_rate(
    uint32_t freq_hz,
    uint32_t divider,
    hackrfdk_set_sample_rate_params_le_t* out_params);

uint32_t hackrfdk_normalize_lna_gain(uint32_t requested_db);
uint32_t hackrfdk_normalize_vga_gain(uint32_t requested_db);
uint32_t hackrfdk_normalize_txvga_gain(uint32_t requested_db);

#endif /* LIBHACKRF_DRIVERKIT_PROTOCOL_HELPERS_H */

