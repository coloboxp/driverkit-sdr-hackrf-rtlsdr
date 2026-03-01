#include "libhackrf_driverkit/protocol_helpers.h"

#include <limits.h>

static uint32_t to_le32(uint32_t value) {
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
  return ((value & 0x000000FFu) << 24) | ((value & 0x0000FF00u) << 8) |
         ((value & 0x00FF0000u) >> 8) | ((value & 0xFF000000u) >> 24);
#else
  return value;
#endif
}

bool hackrfdk_encode_set_freq(
    uint64_t freq_hz,
    hackrfdk_set_freq_params_le_t* out_params) {
  uint64_t freq_mhz = 0;
  uint64_t hz_remainder = 0;

  if (out_params == 0) {
    return false;
  }

  freq_mhz = freq_hz / 1000000ULL;
  hz_remainder = freq_hz % 1000000ULL;

  if (freq_mhz > UINT32_MAX) {
    return false;
  }

  out_params->freq_mhz_le = to_le32((uint32_t)freq_mhz);
  out_params->freq_hz_le = to_le32((uint32_t)hz_remainder);
  return true;
}

bool hackrfdk_encode_set_sample_rate(
    uint32_t freq_hz,
    uint32_t divider,
    hackrfdk_set_sample_rate_params_le_t* out_params) {
  if (out_params == 0 || divider == 0) {
    return false;
  }

  out_params->freq_hz_le = to_le32(freq_hz);
  out_params->divider_le = to_le32(divider);
  return true;
}

uint32_t hackrfdk_normalize_lna_gain(uint32_t requested_db) {
  if (requested_db > 40) {
    requested_db = 40;
  }
  return requested_db & ~0x07u;
}

uint32_t hackrfdk_normalize_vga_gain(uint32_t requested_db) {
  if (requested_db > 62) {
    requested_db = 62;
  }
  return requested_db & ~0x01u;
}

uint32_t hackrfdk_normalize_txvga_gain(uint32_t requested_db) {
  if (requested_db > 47) {
    requested_db = 47;
  }
  return requested_db;
}

