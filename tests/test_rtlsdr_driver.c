#include "librtlsdr_driverkit/rtlsdr_driver.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "librtlsdr_driverkit/protocol_helpers.h"

typedef struct mock_call {
  bool direction_in;
  uint16_t value;
  uint16_t index;
  uint16_t length;
  uint8_t payload[2];
  uint8_t response[2];
} mock_call_t;

typedef struct mock_transport {
  const mock_call_t* calls;
  size_t call_count;
  size_t cursor;
  int tuner_set_center_freq_calls;
  int tuner_set_gain_mode_calls;
  int tuner_set_gain_calls;
  uint32_t last_center_freq_hz;
  int last_gain_mode;
  int last_gain_tenth_db;
} mock_transport_t;

static int mock_control_transfer(
    void* ctx,
    bool direction_in,
    uint8_t request,
    uint16_t value,
    uint16_t index,
    void* data,
    uint16_t length) {
  mock_transport_t* mock = (mock_transport_t*)ctx;
  const mock_call_t* expected = 0;

  assert(mock != 0);
  assert(mock->cursor < mock->call_count);
  expected = &mock->calls[mock->cursor++];

  assert(request == 0u);
  assert(expected->direction_in == direction_in);
  assert(expected->value == value);
  assert(expected->index == index);
  assert(expected->length == length);

  if (length > 0u) {
    if (direction_in) {
      memcpy(data, expected->response, length);
    } else {
      assert(memcmp(data, expected->payload, length) == 0);
    }
  }
  return (int)length;
}

static int mock_tuner_set_center_freq(void* ctx, uint32_t freq_hz) {
  mock_transport_t* mock = (mock_transport_t*)ctx;
  mock->tuner_set_center_freq_calls += 1;
  mock->last_center_freq_hz = freq_hz;
  return 0;
}

static int mock_tuner_set_gain_mode(void* ctx, int manual_mode) {
  mock_transport_t* mock = (mock_transport_t*)ctx;
  mock->tuner_set_gain_mode_calls += 1;
  mock->last_gain_mode = manual_mode;
  return 0;
}

static int mock_tuner_set_gain(void* ctx, int gain_tenth_db) {
  mock_transport_t* mock = (mock_transport_t*)ctx;
  mock->tuner_set_gain_calls += 1;
  mock->last_gain_tenth_db = gain_tenth_db;
  return 0;
}

static void append_call(
    mock_call_t calls[],
    size_t* call_count,
    bool direction_in,
    uint16_t value,
    uint16_t index,
    uint16_t length,
    const uint8_t payload[2],
    const uint8_t response[2]) {
  mock_call_t* call = &calls[*call_count];
  memset(call, 0, sizeof(*call));
  call->direction_in = direction_in;
  call->value = value;
  call->index = index;
  call->length = length;
  if (payload != 0) {
    call->payload[0] = payload[0];
    call->payload[1] = payload[1];
  }
  if (response != 0) {
    call->response[0] = response[0];
    call->response[1] = response[1];
  }
  *call_count += 1u;
}

static void append_write_reg(
    mock_call_t calls[],
    size_t* call_count,
    uint8_t block,
    uint16_t addr,
    uint16_t value,
    uint8_t len) {
  uint8_t payload[2] = {0u, 0u};
  rtlsdrdk_encode_register_value(value, len, payload);
  append_call(
      calls,
      call_count,
      false,
      addr,
      rtlsdrdk_make_block_index(block, true),
      len,
      payload,
      0);
}

static void append_demod_write_reg(
    mock_call_t calls[],
    size_t* call_count,
    uint8_t page,
    uint16_t addr,
    uint16_t value,
    uint8_t len) {
  const uint8_t flush[2] = {0u, 0u};
  uint8_t payload[2] = {0u, 0u};

  rtlsdrdk_encode_register_value(value, len, payload);
  append_call(
      calls,
      call_count,
      false,
      rtlsdrdk_make_demod_address(addr),
      rtlsdrdk_make_demod_index(page, true),
      len,
      payload,
      0);
  append_call(
      calls,
      call_count,
      true,
      rtlsdrdk_make_demod_address(0x01u),
      rtlsdrdk_make_demod_index(0x0au, false),
      1u,
      0,
      flush);
}

static void append_expected_init(mock_call_t calls[], size_t* call_count) {
  unsigned int i = 0u;

  append_write_reg(calls, call_count, RTLSDRDK_BLOCK_USB, RTLSDRDK_USB_SYSCTL, 0x09u, 1u);
  append_write_reg(calls, call_count, RTLSDRDK_BLOCK_USB, RTLSDRDK_USB_EPA_MAXPKT, 0x0002u, 2u);
  append_write_reg(calls, call_count, RTLSDRDK_BLOCK_USB, RTLSDRDK_USB_EPA_CTL, 0x1002u, 2u);
  append_write_reg(calls, call_count, RTLSDRDK_BLOCK_SYS, RTLSDRDK_SYS_DEMOD_CTL_1, 0x22u, 1u);
  append_write_reg(calls, call_count, RTLSDRDK_BLOCK_SYS, RTLSDRDK_SYS_DEMOD_CTL, 0xe8u, 1u);

  append_demod_write_reg(calls, call_count, 1u, 0x01u, 0x14u, 1u);
  append_demod_write_reg(calls, call_count, 1u, 0x01u, 0x10u, 1u);
  append_demod_write_reg(calls, call_count, 1u, 0x15u, 0x00u, 1u);
  append_demod_write_reg(calls, call_count, 1u, 0x16u, 0x0000u, 2u);

  for (i = 0u; i < 6u; ++i) {
    append_demod_write_reg(calls, call_count, 1u, (uint16_t)(0x16u + i), 0x00u, 1u);
  }

  append_demod_write_reg(calls, call_count, 0u, 0x19u, 0x05u, 1u);
  append_demod_write_reg(calls, call_count, 1u, 0x93u, 0xf0u, 1u);
  append_demod_write_reg(calls, call_count, 1u, 0x94u, 0x0fu, 1u);
  append_demod_write_reg(calls, call_count, 1u, 0x11u, 0x00u, 1u);
  append_demod_write_reg(calls, call_count, 1u, 0x04u, 0x00u, 1u);
  append_demod_write_reg(calls, call_count, 0u, 0x61u, 0x60u, 1u);
  append_demod_write_reg(calls, call_count, 0u, 0x06u, 0x80u, 1u);
  append_demod_write_reg(calls, call_count, 1u, 0xb1u, 0x1bu, 1u);
  append_demod_write_reg(calls, call_count, 0u, 0x0du, 0x83u, 1u);
}

static void append_expected_sample_rate(
    mock_call_t calls[],
    size_t* call_count,
    uint32_t sample_rate_hz) {
  rtlsdrdk_sample_rate_config_t cfg = {0};
  assert(rtlsdrdk_compute_sample_rate(RTLSDRDK_DEF_RTL_XTAL_FREQ, sample_rate_hz, &cfg));

  append_demod_write_reg(calls, call_count, 1u, 0x9fu, cfg.register_9f, 2u);
  append_demod_write_reg(calls, call_count, 1u, 0xa1u, cfg.register_a1, 2u);
  append_demod_write_reg(calls, call_count, 1u, 0x01u, 0x14u, 1u);
  append_demod_write_reg(calls, call_count, 1u, 0x01u, 0x10u, 1u);
}

static void append_expected_reset_buffer(mock_call_t calls[], size_t* call_count) {
  append_write_reg(calls, call_count, RTLSDRDK_BLOCK_USB, RTLSDRDK_USB_EPA_CTL, 0x1002u, 2u);
  append_write_reg(calls, call_count, RTLSDRDK_BLOCK_USB, RTLSDRDK_USB_EPA_CTL, 0x0000u, 2u);
}

static void append_expected_close(mock_call_t calls[], size_t* call_count) {
  append_write_reg(calls, call_count, RTLSDRDK_BLOCK_SYS, RTLSDRDK_SYS_DEMOD_CTL, 0x20u, 1u);
}

int main(void) {
  mock_call_t calls[128] = {0};
  size_t expected_call_count = 0u;
  mock_transport_t mock = {0};
  rtlsdrdk_transport_t transport = {0};
  rtlsdrdk_device_t* dev = 0;
  uint8_t rx_payload[64] = {0};
  uint8_t rx_out[64] = {0};
  rtlsdrdk_stream_stats_t stats = {0};
  size_t i = 0u;

  append_expected_init(calls, &expected_call_count);
  append_expected_sample_rate(calls, &expected_call_count, 2048000u);
  append_expected_reset_buffer(calls, &expected_call_count);
  append_expected_close(calls, &expected_call_count);

  mock.calls = calls;
  mock.call_count = expected_call_count;

  transport.ctx = &mock;
  transport.control_transfer = mock_control_transfer;
  transport.tuner_set_center_freq = mock_tuner_set_center_freq;
  transport.tuner_set_gain_mode = mock_tuner_set_gain_mode;
  transport.tuner_set_gain = mock_tuner_set_gain;

  for (i = 0u; i < sizeof(rx_payload); ++i) {
    rx_payload[i] = (uint8_t)i;
  }

  assert(rtlsdrdk_set_center_freq(0, 100000000u) == RTLSDRDK_STATUS_BAD_ARG);
  assert(rtlsdrdk_device_create(&dev, &transport, 2048u) == RTLSDRDK_STATUS_OK);
  assert(dev != 0);

  assert(rtlsdrdk_set_center_freq(dev, 100000000u) == RTLSDRDK_STATUS_STATE);
  assert(rtlsdrdk_set_sample_rate(dev, 2048000u) == RTLSDRDK_STATUS_STATE);
  assert(rtlsdrdk_start_rx(dev) == RTLSDRDK_STATUS_STATE);

  assert(rtlsdrdk_open(dev) == RTLSDRDK_STATUS_OK);
  assert(rtlsdrdk_open(dev) == RTLSDRDK_STATUS_OK);

  assert(rtlsdrdk_set_center_freq(dev, 100000000u) == RTLSDRDK_STATUS_OK);
  assert(rtlsdrdk_set_tuner_gain_mode(dev, 1) == RTLSDRDK_STATUS_OK);
  assert(rtlsdrdk_set_tuner_gain(dev, 207) == RTLSDRDK_STATUS_OK);
  assert(rtlsdrdk_set_sample_rate(dev, 2048000u) == RTLSDRDK_STATUS_OK);

  assert(rtlsdrdk_get_center_freq(dev) == 100000000u);
  assert(rtlsdrdk_get_sample_rate(dev) == 2048000u);
  assert(rtlsdrdk_get_tuner_gain_mode(dev) == 1);
  assert(rtlsdrdk_get_tuner_gain(dev) == 207);

  assert(rtlsdrdk_write_rx_samples(dev, rx_payload, sizeof(rx_payload)) == 0u);
  assert(rtlsdrdk_start_rx(dev) == RTLSDRDK_STATUS_OK);
  assert(rtlsdrdk_start_rx(dev) == RTLSDRDK_STATUS_OK);
  assert(rtlsdrdk_write_rx_samples(dev, rx_payload, sizeof(rx_payload)) == sizeof(rx_payload));
  assert(rtlsdrdk_read_rx_samples(dev, rx_out, sizeof(rx_out)) == sizeof(rx_payload));
  assert(memcmp(rx_out, rx_payload, sizeof(rx_payload)) == 0);
  assert(rtlsdrdk_stop_rx(dev) == RTLSDRDK_STATUS_OK);
  assert(rtlsdrdk_stop_rx(dev) == RTLSDRDK_STATUS_OK);

  assert(rtlsdrdk_get_stats(dev, &stats) == RTLSDRDK_STATUS_OK);
  assert(stats.rx_bytes_written == sizeof(rx_payload));
  assert(stats.rx_dropped_bytes == 0u);
  assert(stats.rx_overrun_events == 0u);

  assert(mock.tuner_set_center_freq_calls == 1);
  assert(mock.last_center_freq_hz == 100000000u);
  assert(mock.tuner_set_gain_mode_calls == 1);
  assert(mock.last_gain_mode == 1);
  assert(mock.tuner_set_gain_calls == 1);
  assert(mock.last_gain_tenth_db == 207);

  assert(rtlsdrdk_close(dev) == RTLSDRDK_STATUS_OK);
  assert(rtlsdrdk_close(dev) == RTLSDRDK_STATUS_OK);
  assert(mock.cursor == mock.call_count);
  rtlsdrdk_device_destroy(dev);

  {
    rtlsdrdk_device_t* dev_no_tuner = 0;
    rtlsdrdk_transport_t no_tuner_transport = {0};

    no_tuner_transport.ctx = 0;
    no_tuner_transport.control_transfer = 0;
    no_tuner_transport.tuner_set_center_freq = 0;
    no_tuner_transport.tuner_set_gain_mode = 0;
    no_tuner_transport.tuner_set_gain = 0;

    assert(rtlsdrdk_device_create(&dev_no_tuner, &no_tuner_transport, 2048u) == RTLSDRDK_STATUS_OK);
    assert(rtlsdrdk_open(dev_no_tuner) == RTLSDRDK_STATUS_OK);
    assert(rtlsdrdk_set_center_freq(dev_no_tuner, 915000000u) == RTLSDRDK_STATUS_STATE);
    assert(rtlsdrdk_set_tuner_gain_mode(dev_no_tuner, 1) == RTLSDRDK_STATUS_STATE);
    assert(rtlsdrdk_set_tuner_gain(dev_no_tuner, 297) == RTLSDRDK_STATUS_STATE);
    assert(rtlsdrdk_close(dev_no_tuner) == RTLSDRDK_STATUS_OK);
    rtlsdrdk_device_destroy(dev_no_tuner);
  }

  return 0;
}
