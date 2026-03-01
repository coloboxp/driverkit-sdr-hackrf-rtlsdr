#include "libhackrf_driverkit/protocol_helpers.h"

#include <assert.h>

static uint32_t from_le32(uint32_t value) {
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
  return ((value & 0x000000FFu) << 24) | ((value & 0x0000FF00u) << 8) |
         ((value & 0x00FF0000u) >> 8) | ((value & 0xFF000000u) >> 24);
#else
  return value;
#endif
}

int main(void) {
  hackrfdk_set_freq_params_le_t freq = {0};
  hackrfdk_set_sample_rate_params_le_t sample_rate = {0};

  assert(hackrfdk_encode_set_freq(1000000ULL, 0) == false);
  assert(hackrfdk_encode_set_freq(915123456ULL, &freq) == true);
  assert(from_le32(freq.freq_mhz_le) == 915u);
  assert(from_le32(freq.freq_hz_le) == 123456u);

  assert(hackrfdk_encode_set_freq(2450000000ULL, &freq) == true);
  assert(from_le32(freq.freq_mhz_le) == 2450u);
  assert(from_le32(freq.freq_hz_le) == 0u);
  assert(hackrfdk_encode_set_freq(UINT64_MAX, &freq) == false);

  assert(hackrfdk_encode_set_sample_rate(10000000u, 1u, 0) == false);
  assert(hackrfdk_encode_set_sample_rate(10000000u, 1u, &sample_rate) == true);
  assert(from_le32(sample_rate.freq_hz_le) == 10000000u);
  assert(from_le32(sample_rate.divider_le) == 1u);
  assert(hackrfdk_encode_set_sample_rate(10000000u, 0u, &sample_rate) == false);

  assert(hackrfdk_normalize_lna_gain(39u) == 32u);
  assert(hackrfdk_normalize_lna_gain(49u) == 40u);

  assert(hackrfdk_normalize_vga_gain(61u) == 60u);
  assert(hackrfdk_normalize_vga_gain(64u) == 62u);

  assert(hackrfdk_normalize_txvga_gain(45u) == 45u);
  assert(hackrfdk_normalize_txvga_gain(55u) == 47u);

  return 0;
}
