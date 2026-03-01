#include "rtl-sdr.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static int g_async_calls = 0;

static void async_cb(unsigned char* buf, uint32_t len, void* ctx) {
  rtlsdr_dev_t* dev = (rtlsdr_dev_t*)ctx;
  assert(buf != NULL);
  assert(len > 0u);
  g_async_calls += 1;
  if (g_async_calls >= 2) {
    assert(rtlsdr_cancel_async(dev) == 0);
  }
}

int main(void) {
  (void)&rtlsdr_get_device_count;
  (void)&rtlsdr_get_device_name;
  (void)&rtlsdr_get_device_usb_strings;
  (void)&rtlsdr_get_index_by_serial;
  (void)&rtlsdr_open;
  (void)&rtlsdr_close;
  (void)&rtlsdr_set_xtal_freq;
  (void)&rtlsdr_get_xtal_freq;
  (void)&rtlsdr_get_usb_strings;
  (void)&rtlsdr_write_eeprom;
  (void)&rtlsdr_read_eeprom;
  (void)&rtlsdr_set_center_freq;
  (void)&rtlsdr_get_center_freq;
  (void)&rtlsdr_set_freq_correction;
  (void)&rtlsdr_get_freq_correction;
  (void)&rtlsdr_get_tuner_type;
  (void)&rtlsdr_get_tuner_gains;
  (void)&rtlsdr_set_tuner_gain;
  (void)&rtlsdr_set_tuner_bandwidth;
  (void)&rtlsdr_get_tuner_gain;
  (void)&rtlsdr_set_tuner_if_gain;
  (void)&rtlsdr_set_tuner_gain_mode;
  (void)&rtlsdr_set_sample_rate;
  (void)&rtlsdr_get_sample_rate;
  (void)&rtlsdr_set_testmode;
  (void)&rtlsdr_set_agc_mode;
  (void)&rtlsdr_set_direct_sampling;
  (void)&rtlsdr_get_direct_sampling;
  (void)&rtlsdr_set_offset_tuning;
  (void)&rtlsdr_get_offset_tuning;
  (void)&rtlsdr_reset_buffer;
  (void)&rtlsdr_read_sync;
  (void)&rtlsdr_wait_async;
  (void)&rtlsdr_read_async;
  (void)&rtlsdr_cancel_async;
  (void)&rtlsdr_set_bias_tee;
  (void)&rtlsdr_set_bias_tee_gpio;

  {
    rtlsdr_dev_t* dev = NULL;
    int gains[32] = {0};
    int gain_count = 0;
    uint8_t eeprom[8] = {1,2,3,4,5,6,7,8};
    uint8_t eeprom_out[8] = {0};
    uint8_t sync_buf[1024] = {0};
    int n_read = 0;

    assert(rtlsdr_get_device_count() >= 1u);
    assert(rtlsdr_open(&dev, 0u) == 0);
    assert(dev != NULL);

    assert(rtlsdr_set_center_freq(dev, 100000000u) == 0);
    assert(rtlsdr_set_sample_rate(dev, 2048000u) == 0);
    assert(rtlsdr_get_sample_rate(dev) == 2048000u);
    assert(rtlsdr_set_tuner_gain_mode(dev, 1) == 0);
    assert(rtlsdr_set_tuner_gain(dev, 207) == 0);
    assert(rtlsdr_get_tuner_gain(dev) == 207);
    gain_count = rtlsdr_get_tuner_gains(dev, gains);
    assert(gain_count == 29);
    assert(gains[0] == 0);
    assert(gains[gain_count - 1] == 496);
    assert(rtlsdr_get_tuner_gains(dev, NULL) == gain_count);
    assert(rtlsdr_set_direct_sampling(dev, 2) == 0);
    assert(rtlsdr_get_direct_sampling(dev) == 2);
    assert(rtlsdr_set_offset_tuning(dev, 1) == 0);
    assert(rtlsdr_get_offset_tuning(dev) == 1);
    assert(rtlsdr_set_freq_correction(dev, 12) == 0);
    assert(rtlsdr_get_freq_correction(dev) == 12);

    assert(rtlsdr_write_eeprom(dev, eeprom, 0u, (uint16_t)sizeof(eeprom)) == 0);
    assert(rtlsdr_read_eeprom(dev, eeprom_out, 0u, (uint16_t)sizeof(eeprom_out)) == 0);
    assert(memcmp(eeprom, eeprom_out, sizeof(eeprom)) == 0);

    assert(rtlsdr_reset_buffer(dev) == 0);
    assert(rtlsdr_read_sync(dev, sync_buf, (int)sizeof(sync_buf), &n_read) == 0);
    assert(n_read == (int)sizeof(sync_buf));
    assert(sync_buf[0] != 0u || sync_buf[1] != 0u);

    assert(rtlsdr_read_async(dev, async_cb, dev, 4u, 16384u) == 0);
    assert(g_async_calls >= 2);

    assert(rtlsdr_set_bias_tee(dev, 1) == 0);
    assert(rtlsdr_set_bias_tee_gpio(dev, 2, 1) == 0);

    assert(rtlsdr_close(dev) == 0);
  }

  return 0;
}
