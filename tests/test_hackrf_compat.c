#include "hackrf.h"
#include "libhackrf_driverkit/hackrf_driver.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static int g_rx_callbacks = 0;
static int g_tx_callbacks = 0;
static int g_tx_complete_callbacks = 0;
static int g_tx_flush_callbacks = 0;
static int g_transport_open_calls = 0;
static int g_transport_close_calls = 0;
static int g_transport_control_calls = 0;

static int test_control_transfer(
    void* ctx,
    bool direction_in,
    uint8_t request,
    uint16_t value,
    uint16_t index,
    void* data,
    uint16_t length) {
  (void)ctx;
  (void)request;
  (void)value;
  (void)index;
  g_transport_control_calls += 1;

  if (direction_in && data != NULL && length > 0u) {
    memset(data, 0, length);
    ((uint8_t*)data)[0] = 1u;
  }

  return (int)length;
}

int hackrfdk_compat_transport_open(
    hackrf_device* device,
    hackrfdk_transport_t* out_transport) {
  g_transport_open_calls += 1;
  if (device == NULL || out_transport == NULL) {
    return HACKRF_ERROR_INVALID_PARAM;
  }

  out_transport->ctx = device;
  out_transport->control_transfer = test_control_transfer;
  return HACKRF_SUCCESS;
}

void hackrfdk_compat_transport_close(
    hackrf_device* device,
    const hackrfdk_transport_t* transport) {
  (void)device;
  (void)transport;
  g_transport_close_calls += 1;
}

static int rx_cb(hackrf_transfer* transfer) {
  if (transfer == NULL || transfer->buffer == NULL) {
    return 1;
  }
  g_rx_callbacks += 1;
  if (transfer->valid_length <= 0) {
    return 1;
  }
  return 0;
}

static int tx_cb(hackrf_transfer* transfer) {
  int i = 0;
  if (transfer == NULL || transfer->buffer == NULL) {
    return 1;
  }
  g_tx_callbacks += 1;
  for (i = 0; i < transfer->buffer_length; ++i) {
    transfer->buffer[i] = (uint8_t)(i & 0xFF);
  }
  transfer->valid_length = transfer->buffer_length;
  return g_tx_callbacks > 1 ? 1 : 0;
}

static void tx_complete_cb(hackrf_transfer* transfer, int success) {
  (void)transfer;
  if (success != 0) {
    g_tx_complete_callbacks += 1;
  }
}

static void tx_flush_cb(void* ctx, int success) {
  int* marker = (int*)ctx;
  if (success != 0 && marker != NULL) {
    *marker = 1;
  }
  g_tx_flush_callbacks += 1;
}

int main(void) {
  (void)&hackrf_init;
  (void)&hackrf_exit;
  (void)&hackrf_library_version;
  (void)&hackrf_library_release;
  (void)&hackrf_device_list;
  (void)&hackrf_device_list_open;
  (void)&hackrf_device_list_bus_sharing;
  (void)&hackrf_device_list_free;
  (void)&hackrf_open;
  (void)&hackrf_open_by_serial;
  (void)&hackrf_close;
  (void)&hackrf_start_rx;
  (void)&hackrf_stop_rx;
  (void)&hackrf_start_tx;
  (void)&hackrf_set_tx_block_complete_callback;
  (void)&hackrf_enable_tx_flush;
  (void)&hackrf_stop_tx;
  (void)&hackrf_get_m0_state;
  (void)&hackrf_read_selftest;
  (void)&hackrf_test_rtc_osc;
  (void)&hackrf_read_adc;
  (void)&hackrf_set_tx_underrun_limit;
  (void)&hackrf_set_rx_overrun_limit;
  (void)&hackrf_is_streaming;
  (void)&hackrf_max2837_read;
  (void)&hackrf_max2831_read;
  (void)&hackrf_max2837_write;
  (void)&hackrf_max2831_write;
  (void)&hackrf_si5351c_read;
  (void)&hackrf_si5351c_write;
  (void)&hackrf_set_baseband_filter_bandwidth;
  (void)&hackrf_rffc5071_read;
  (void)&hackrf_rffc5071_write;
  (void)&hackrf_fpga_read_register;
  (void)&hackrf_fpga_write_register;
  (void)&hackrf_spiflash_erase;
  (void)&hackrf_spiflash_write;
  (void)&hackrf_spiflash_read;
  (void)&hackrf_spiflash_status;
  (void)&hackrf_spiflash_clear_status;
  (void)&hackrf_cpld_write;
  (void)&hackrf_board_id_read;
  (void)&hackrf_version_string_read;
  (void)&hackrf_usb_api_version_read;
  (void)&hackrf_set_freq;
  (void)&hackrf_set_freq_explicit;
  (void)&hackrf_set_sample_rate_manual;
  (void)&hackrf_set_sample_rate;
  (void)&hackrf_set_amp_enable;
  (void)&hackrf_board_partid_serialno_read;
  (void)&hackrf_set_lna_gain;
  (void)&hackrf_set_vga_gain;
  (void)&hackrf_set_txvga_gain;
  (void)&hackrf_set_antenna_enable;
  (void)&hackrf_error_name;
  (void)&hackrf_board_id_name;
  (void)&hackrf_board_id_platform;
  (void)&hackrf_usb_board_id_name;
  (void)&hackrf_filter_path_name;
  (void)&hackrf_compute_baseband_filter_bw_round_down_lt;
  (void)&hackrf_compute_baseband_filter_bw;
  (void)&hackrf_set_hw_sync_mode;
  (void)&hackrf_init_sweep;
  (void)&hackrf_get_operacake_boards;
  (void)&hackrf_set_operacake_mode;
  (void)&hackrf_get_operacake_mode;
  (void)&hackrf_set_operacake_ports;
  (void)&hackrf_set_operacake_dwell_times;
  (void)&hackrf_set_operacake_freq_ranges;
  (void)&hackrf_reset;
  (void)&hackrf_set_operacake_ranges;
  (void)&hackrf_set_clkout_enable;
  (void)&hackrf_get_clkin_status;
  (void)&hackrf_operacake_gpio_test;
  (void)&hackrf_cpld_checksum;
  (void)&hackrf_set_ui_enable;
  (void)&hackrf_start_rx_sweep;
  (void)&hackrf_get_transfer_buffer_size;
  (void)&hackrf_get_transfer_queue_depth;
  (void)&hackrf_board_rev_read;
  (void)&hackrf_board_rev_name;
  (void)&hackrf_supported_platform_read;
  (void)&hackrf_set_leds;
  (void)&hackrf_set_user_bias_t_opts;
  (void)&hackrf_set_p1_ctrl;
  (void)&hackrf_set_p2_ctrl;
  (void)&hackrf_set_clkin_ctrl;
  (void)&hackrf_set_narrowband_filter;
  (void)&hackrf_set_fpga_bitstream;
  (void)&hackrf_radio_read_register;
  (void)&hackrf_radio_write_register;

  assert(hackrf_init() == HACKRF_SUCCESS);

  {
    hackrf_device_list_t* list = hackrf_device_list();
    hackrf_device* dev = NULL;
    int flush_marker = 0;
    char version[64] = {0};
    uint16_t usb_api = 0;
    uint16_t reg16 = 0;
    uint8_t reg8 = 0;
    unsigned char flash_write[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    unsigned char flash_read[8] = {0};
    uint32_t crc = 0;
    uint16_t gpio_test = 0xffff;
    uint8_t clkin_status = 0;
    uint8_t board_rev = 0;
    uint8_t board_id = 0;
    uint32_t platforms = 0;
    uint64_t radio_value = 0;
    uint16_t sweep_ranges[2] = {2400u, 2500u};
    uint8_t legacy_ranges[5] = {0x09u, 0x60u, 0x09u, 0xC4u, OPERACAKE_PA1};
    hackrf_m0_state m0_state = {0};
    read_partid_serialno_t serial = {0};
    hackrf_selftest selftest = {0};
    bool rtc_pass = false;
    uint16_t adc_value = 0;

    assert(list != NULL);
    assert(hackrf_device_list_open(list, 0, &dev) == HACKRF_SUCCESS);
    assert(dev != NULL);

    assert(hackrf_set_freq(dev, 915000000ULL) == HACKRF_SUCCESS);
    assert(hackrf_set_sample_rate_manual(dev, 10000000u, 1u) == HACKRF_SUCCESS);
    assert(hackrf_set_lna_gain(dev, 24u) == HACKRF_SUCCESS);
    assert(hackrf_set_vga_gain(dev, 40u) == HACKRF_SUCCESS);
    assert(hackrf_set_txvga_gain(dev, 20u) == HACKRF_SUCCESS);
    assert(hackrf_set_amp_enable(dev, 1u) == HACKRF_SUCCESS);
    assert(hackrf_set_antenna_enable(dev, 1u) == HACKRF_SUCCESS);

    assert(hackrf_start_rx(dev, rx_cb, NULL) == HACKRF_SUCCESS);
    assert(hackrf_is_streaming(dev) == HACKRF_TRUE);
    assert(g_rx_callbacks > 0);
    assert(hackrf_stop_rx(dev) == HACKRF_SUCCESS);

    assert(hackrf_init_sweep(dev, sweep_ranges, 1, 16384u, 1000000u, 0u, INTERLEAVED) == HACKRF_SUCCESS);
    assert(hackrf_start_rx_sweep(dev, rx_cb, NULL) == HACKRF_SUCCESS);
    assert(hackrf_stop_rx(dev) == HACKRF_SUCCESS);

    assert(hackrf_set_tx_block_complete_callback(dev, tx_complete_cb) == HACKRF_SUCCESS);
    assert(hackrf_enable_tx_flush(dev, tx_flush_cb, &flush_marker) == HACKRF_SUCCESS);
    assert(hackrf_set_tx_underrun_limit(dev, 1024u) == HACKRF_SUCCESS);
    assert(hackrf_start_tx(dev, tx_cb, NULL) == HACKRF_SUCCESS);
    assert(hackrf_stop_tx(dev) == HACKRF_SUCCESS);
    assert(g_tx_callbacks > 0);
    assert(g_tx_complete_callbacks > 0);
    assert(g_tx_flush_callbacks > 0);
    assert(flush_marker == 1);

    assert(hackrf_max2837_write(dev, 12u, 0x1234u) == HACKRF_SUCCESS);
    assert(hackrf_max2837_read(dev, 12u, &reg16) == HACKRF_SUCCESS);
    assert(reg16 == 0x1234u);
    assert(hackrf_max2831_write(dev, 7u, 0x00AAu) == HACKRF_SUCCESS);
    assert(hackrf_max2831_read(dev, 7u, &reg16) == HACKRF_SUCCESS);
    assert(reg16 == 0x00AAu);
    assert(hackrf_rffc5071_write(dev, 4u, 0x0F0Fu) == HACKRF_SUCCESS);
    assert(hackrf_rffc5071_read(dev, 4u, &reg16) == HACKRF_SUCCESS);
    assert(reg16 == 0x0F0Fu);
    assert(hackrf_si5351c_write(dev, 0x0010u, 0xBEEFu) == HACKRF_SUCCESS);
    assert(hackrf_si5351c_read(dev, 0x0010u, &reg16) == HACKRF_SUCCESS);
    assert(reg16 == 0xBEEFu);
    assert(hackrf_fpga_write_register(dev, 0x22u, 0x5Au) == HACKRF_SUCCESS);
    assert(hackrf_fpga_read_register(dev, 0x22u, &reg8) == HACKRF_SUCCESS);
    assert(reg8 == 0x5Au);
    assert(hackrf_radio_write_register(dev, 1u, 3u, 0x1122334455667788ULL) == HACKRF_SUCCESS);
    assert(hackrf_radio_read_register(dev, 1u, 3u, &radio_value) == HACKRF_SUCCESS);
    assert(radio_value == 0x1122334455667788ULL);

    assert(hackrf_spiflash_erase(dev) == HACKRF_SUCCESS);
    assert(hackrf_spiflash_write(dev, 0u, (uint16_t)sizeof(flash_write), flash_write) == HACKRF_SUCCESS);
    assert(hackrf_spiflash_read(dev, 0u, (uint16_t)sizeof(flash_read), flash_read) == HACKRF_SUCCESS);
    assert(memcmp(flash_write, flash_read, sizeof(flash_write)) == 0);

    assert(hackrf_cpld_write(dev, flash_write, (unsigned int)sizeof(flash_write)) == HACKRF_SUCCESS);
    assert(hackrf_cpld_checksum(dev, &crc) == HACKRF_SUCCESS);
    assert(crc != 0u);

    assert(hackrf_set_clkout_enable(dev, 1u) == HACKRF_SUCCESS);
    assert(hackrf_set_clkin_ctrl(dev, CLKIN_SIGNAL_P1) == HACKRF_SUCCESS);
    assert(hackrf_get_clkin_status(dev, &clkin_status) == HACKRF_SUCCESS);
    assert(clkin_status == 1u);
    assert(hackrf_set_operacake_mode(dev, 0u, OPERACAKE_MODE_FREQUENCY) == HACKRF_SUCCESS);
    assert(hackrf_set_operacake_ports(dev, 0u, OPERACAKE_PA1, OPERACAKE_PB1) == HACKRF_SUCCESS);
    assert(hackrf_set_operacake_ports(dev, 0u, OPERACAKE_PA1, OPERACAKE_PA2) == HACKRF_ERROR_INVALID_PARAM);
    assert(hackrf_set_operacake_ranges(dev, legacy_ranges, (uint8_t)sizeof(legacy_ranges)) == HACKRF_SUCCESS);
    assert(hackrf_operacake_gpio_test(dev, 0u, &gpio_test) == HACKRF_SUCCESS);
    assert(gpio_test == 0u);

    assert(hackrf_board_id_read(dev, &board_id) == HACKRF_SUCCESS);
    assert(board_id != BOARD_ID_UNDETECTED);
    assert(hackrf_board_rev_read(dev, &board_rev) == HACKRF_SUCCESS);
    assert(board_rev != BOARD_REV_UNDETECTED);
    assert(hackrf_supported_platform_read(dev, &platforms) == HACKRF_SUCCESS);
    assert(platforms != 0u);
    assert(hackrf_get_m0_state(dev, &m0_state) == HACKRF_SUCCESS);
    assert(hackrf_board_partid_serialno_read(dev, &serial) == HACKRF_SUCCESS);
    assert(hackrf_read_selftest(dev, &selftest) == HACKRF_SUCCESS);
    assert(selftest.pass);
    assert(hackrf_test_rtc_osc(dev, &rtc_pass) == HACKRF_SUCCESS);
    assert(rtc_pass);
    assert(hackrf_read_adc(dev, 0u, &adc_value) == HACKRF_SUCCESS);

    assert(hackrf_version_string_read(dev, version, (uint8_t)(sizeof(version) - 1u)) == HACKRF_SUCCESS);
    assert(strlen(version) > 0u);
    assert(hackrf_usb_api_version_read(dev, &usb_api) == HACKRF_SUCCESS);
    assert(usb_api >= 0x0102u);

    assert(hackrf_close(dev) == HACKRF_SUCCESS);
    hackrf_device_list_free(list);
  }

  assert(g_transport_open_calls == 1);
  assert(g_transport_close_calls == 1);
  assert(g_transport_control_calls > 0);

  assert(hackrf_exit() == HACKRF_SUCCESS);
  return 0;
}
