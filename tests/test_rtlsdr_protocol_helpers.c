#include "librtlsdr_driverkit/protocol_helpers.h"

#include <assert.h>

int main(void) {
  rtlsdrdk_sample_rate_config_t cfg = {0};
  rtlsdrdk_sample_rate_config_t cfg_default_xtal = {0};
  uint8_t data[2] = {0};

  assert(rtlsdrdk_is_valid_sample_rate(2048000u));
  assert(rtlsdrdk_is_valid_sample_rate(225001u));
  assert(rtlsdrdk_is_valid_sample_rate(300000u));
  assert(rtlsdrdk_is_valid_sample_rate(900001u));
  assert(!rtlsdrdk_is_valid_sample_rate(225000u));
  assert(!rtlsdrdk_is_valid_sample_rate(500000u));
  assert(!rtlsdrdk_is_valid_sample_rate(5000000u));

  assert(!rtlsdrdk_compute_sample_rate(28800000u, 0u, &cfg));
  assert(!rtlsdrdk_compute_sample_rate(28800000u, 2048000u, 0));
  assert(rtlsdrdk_compute_sample_rate(28800000u, 2048000u, &cfg));
  assert(rtlsdrdk_compute_sample_rate(0u, 2048000u, &cfg_default_xtal));
  assert(cfg.requested_hz == 2048000u);
  assert(cfg.actual_hz == 2048000u);
  assert(cfg.rsamp_ratio == 0x03840000u);
  assert(cfg.register_9f == 0x0384u);
  assert(cfg.register_a1 == 0x0000u);
  assert(cfg_default_xtal.actual_hz == cfg.actual_hz);
  assert(cfg_default_xtal.rsamp_ratio == cfg.rsamp_ratio);

  assert(rtlsdrdk_make_block_index(RTLSDRDK_BLOCK_USB, true) == 0x0110u);
  assert(rtlsdrdk_make_demod_address(0x9fu) == 0x9f20u);
  assert(rtlsdrdk_make_demod_index(1u, true) == 0x11u);

  rtlsdrdk_encode_register_value(0x1234u, 2u, data);
  assert(data[0] == 0x12u && data[1] == 0x34u);

  rtlsdrdk_encode_register_value(0x00abu, 1u, data);
  assert(data[0] == 0xabu && data[1] == 0u);

  return 0;
}
