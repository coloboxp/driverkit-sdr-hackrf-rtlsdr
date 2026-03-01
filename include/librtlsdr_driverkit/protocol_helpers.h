#ifndef LIBRTLSDR_DRIVERKIT_PROTOCOL_HELPERS_H
#define LIBRTLSDR_DRIVERKIT_PROTOCOL_HELPERS_H

#include <stdbool.h>
#include <stdint.h>

#include "librtlsdr_driverkit/driver_contract.h"

bool rtlsdrdk_is_valid_sample_rate(uint32_t sample_rate_hz);

bool rtlsdrdk_compute_sample_rate(
    uint32_t rtl_xtal_hz,
    uint32_t sample_rate_hz,
    rtlsdrdk_sample_rate_config_t* out_config);

uint16_t rtlsdrdk_make_block_index(uint8_t block, bool write);
uint16_t rtlsdrdk_make_demod_address(uint16_t addr);
uint16_t rtlsdrdk_make_demod_index(uint8_t page, bool write);
void rtlsdrdk_encode_register_value(uint16_t value, uint8_t len, uint8_t out_data[2]);

#endif /* LIBRTLSDR_DRIVERKIT_PROTOCOL_HELPERS_H */

