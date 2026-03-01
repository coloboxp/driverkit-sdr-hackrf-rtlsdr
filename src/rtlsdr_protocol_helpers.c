#include "librtlsdr_driverkit/protocol_helpers.h"

#include <limits.h>

bool rtlsdrdk_is_valid_sample_rate(uint32_t sample_rate_hz) {
  if (sample_rate_hz <= 225000u || sample_rate_hz > 3200000u) {
    return false;
  }
  if (sample_rate_hz > 300000u && sample_rate_hz <= 900000u) {
    return false;
  }
  return true;
}

bool rtlsdrdk_compute_sample_rate(
    uint32_t rtl_xtal_hz,
    uint32_t sample_rate_hz,
    rtlsdrdk_sample_rate_config_t* out_config) {
  uint32_t rsamp_ratio = 0u;
  uint32_t real_rsamp_ratio = 0u;
  uint64_t numerator = 0u;

  if (out_config == 0 || !rtlsdrdk_is_valid_sample_rate(sample_rate_hz)) {
    return false;
  }

  if (rtl_xtal_hz == 0u) {
    rtl_xtal_hz = RTLSDRDK_DEF_RTL_XTAL_FREQ;
  }

  numerator = ((uint64_t)rtl_xtal_hz << 22);
  rsamp_ratio = (uint32_t)(numerator / sample_rate_hz);
  rsamp_ratio &= 0x0ffffffcu;
  real_rsamp_ratio = rsamp_ratio | ((rsamp_ratio & 0x08000000u) << 1u);
  if (real_rsamp_ratio == 0u) {
    return false;
  }

  out_config->requested_hz = sample_rate_hz;
  out_config->actual_hz = (uint32_t)(numerator / real_rsamp_ratio);
  out_config->rsamp_ratio = rsamp_ratio;
  out_config->register_9f = (uint16_t)(rsamp_ratio >> 16u);
  out_config->register_a1 = (uint16_t)(rsamp_ratio & USHRT_MAX);
  return true;
}

uint16_t rtlsdrdk_make_block_index(uint8_t block, bool write) {
  return (uint16_t)(((uint16_t)block << 8u) | (write ? 0x10u : 0u));
}

uint16_t rtlsdrdk_make_demod_address(uint16_t addr) {
  return (uint16_t)((addr << 8u) | 0x20u);
}

uint16_t rtlsdrdk_make_demod_index(uint8_t page, bool write) {
  return (uint16_t)((write ? 0x10u : 0u) | page);
}

void rtlsdrdk_encode_register_value(uint16_t value, uint8_t len, uint8_t out_data[2]) {
  if (out_data == 0) {
    return;
  }
  if (len == 1u) {
    out_data[0] = (uint8_t)(value & 0xffu);
    out_data[1] = 0u;
  } else {
    out_data[0] = (uint8_t)((value >> 8u) & 0xffu);
    out_data[1] = (uint8_t)(value & 0xffu);
  }
}

