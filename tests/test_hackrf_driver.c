#include "libhackrf_driverkit/hackrf_driver.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef struct mock_call {
  bool direction_in;
  uint8_t request;
  uint16_t value;
  uint16_t index;
  uint16_t length;
  int return_value;
  uint8_t response[8];
} mock_call_t;

typedef struct mock_transport {
  const mock_call_t* calls;
  size_t call_count;
  size_t cursor;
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

  assert(expected->direction_in == direction_in);
  assert(expected->request == request);
  assert(expected->value == value);
  assert(expected->index == index);
  assert(expected->length == length);

  if (direction_in && length > 0u && data != 0) {
    memcpy(data, expected->response, length);
  }

  return expected->return_value;
}

static void test_happy_path(void) {
  const uint8_t rx_payload[128] = {
      0, 1, 2, 3, 4, 5, 6, 7,
      8, 9, 10, 11, 12, 13, 14, 15};
  const uint8_t tx_payload[20] = {
      10, 11, 12, 13, 14, 15, 16, 17, 18, 19,
      20, 21, 22, 23, 24, 25, 26, 27, 28, 29};
  uint8_t rx_out[128] = {0};
  uint8_t tx_out[32] = {0};

  const mock_call_t calls[] = {
      {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 0, 0, 0, 0, {0}},
      {false, HACKRFDK_VENDOR_REQUEST_SET_FREQ, 0, 0, 8, 8, {0}},
      {false, HACKRFDK_VENDOR_REQUEST_SAMPLE_RATE_SET, 0, 0, 8, 8, {0}},
      {true, HACKRFDK_VENDOR_REQUEST_SET_LNA_GAIN, 0, 32, 1, 1, {1}},
      {true, HACKRFDK_VENDOR_REQUEST_SET_VGA_GAIN, 0, 60, 1, 1, {1}},
      {true, HACKRFDK_VENDOR_REQUEST_SET_TXVGA_GAIN, 0, 47, 1, 1, {1}},
      {false, HACKRFDK_VENDOR_REQUEST_AMP_ENABLE, 1, 0, 0, 0, {0}},
      {false, HACKRFDK_VENDOR_REQUEST_ANTENNA_ENABLE, 1, 0, 0, 0, {0}},
      {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 1, 0, 0, 0, {0}},
      {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 0, 0, 0, 0, {0}},
      {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 2, 0, 0, 0, {0}},
      {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 0, 0, 0, 0, {0}},
      {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 0, 0, 0, 0, {0}},
  };

  mock_transport_t mock = {calls, sizeof(calls) / sizeof(calls[0]), 0u};
  hackrfdk_transport_t transport = {&mock, mock_control_transfer};
  hackrfdk_device_t* dev = 0;
  hackrfdk_stream_stats_t stats = {0};

  assert(hackrfdk_device_create(&dev, &transport, 4096u, 4096u) == HACKRFDK_STATUS_OK);
  assert(dev != 0);

  assert(hackrfdk_open(dev) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_set_freq(dev, 915123456ULL) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_set_sample_rate_manual(dev, 10000000u, 1u) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_set_lna_gain(dev, 39u) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_set_vga_gain(dev, 61u) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_set_txvga_gain(dev, 99u) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_set_amp_enable(dev, true) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_set_antenna_enable(dev, true) == HACKRFDK_STATUS_OK);

  assert(hackrfdk_start_rx(dev) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_start_tx(dev) == HACKRFDK_STATUS_STATE);

  assert(hackrfdk_write_rx_samples(dev, rx_payload, sizeof(rx_payload)) == sizeof(rx_payload));
  assert(hackrfdk_read_rx_samples(dev, rx_out, sizeof(rx_out)) == sizeof(rx_payload));
  assert(memcmp(rx_out, rx_payload, sizeof(rx_payload)) == 0);

  assert(hackrfdk_stop_rx(dev) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_start_tx(dev) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_write_tx_samples(dev, tx_payload, sizeof(tx_payload)) == sizeof(tx_payload));
  assert(hackrfdk_read_tx_samples(dev, tx_out, sizeof(tx_out)) == sizeof(tx_payload));
  assert(memcmp(tx_out, tx_payload, sizeof(tx_payload)) == 0);

  assert(hackrfdk_stop_tx(dev) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_close(dev) == HACKRFDK_STATUS_OK);

  assert(hackrfdk_get_stats(dev, &stats) == HACKRFDK_STATUS_OK);
  assert(stats.rx_bytes_written == sizeof(rx_payload));
  assert(stats.tx_bytes_read == sizeof(tx_payload));
  assert(stats.tx_underrun_events == 1u);

  assert(mock.cursor == mock.call_count);

  hackrfdk_device_destroy(dev);
}

static void test_state_and_argument_validation(void) {
  hackrfdk_device_t* dev = 0;
  hackrfdk_transport_t no_io_transport = {0};
  const uint8_t sample[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  uint8_t out[8] = {0};
  const mock_call_t calls[] = {
      {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 0, 0, 0, 0, {0}},
      {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 1, 0, 0, 0, {0}},
      {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 0, 0, 0, 0, {0}},
      {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 1, 0, 0, 0, {0}},
      {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 0, 0, 0, 0, {0}},
      {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 2, 0, 0, 0, {0}},
      {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 0, 0, 0, 0, {0}},
      {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 0, 0, 0, 0, {0}},
  };
  mock_transport_t mock = {calls, sizeof(calls) / sizeof(calls[0]), 0u};
  hackrfdk_transport_t transport = {&mock, mock_control_transfer};

  assert(hackrfdk_device_create(0, &no_io_transport, 4096u, 4096u) == HACKRFDK_STATUS_BAD_ARG);
  assert(hackrfdk_device_create(&dev, 0, 4096u, 4096u) == HACKRFDK_STATUS_BAD_ARG);
  assert(hackrfdk_device_create(&dev, &no_io_transport, 1u, 4096u) == HACKRFDK_STATUS_BAD_ARG);
  assert(hackrfdk_device_create(&dev, &no_io_transport, 4096u, 1u) == HACKRFDK_STATUS_BAD_ARG);

  /* Control-path transport is required for open/configuration methods. */
  assert(hackrfdk_device_create(&dev, &no_io_transport, 0u, 0u) == HACKRFDK_STATUS_OK);
  assert(dev != 0);
  assert(hackrfdk_open(dev) == HACKRFDK_STATUS_STATE);
  assert(hackrfdk_close(dev) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_set_freq(dev, 915000000ULL) == HACKRFDK_STATUS_STATE);
  assert(hackrfdk_start_rx(dev) == HACKRFDK_STATUS_STATE);
  assert(hackrfdk_start_tx(dev) == HACKRFDK_STATUS_STATE);
  assert(hackrfdk_stop_rx(dev) == HACKRFDK_STATUS_STATE);
  assert(hackrfdk_stop_tx(dev) == HACKRFDK_STATUS_STATE);
  hackrfdk_device_destroy(dev);
  dev = 0;

  assert(hackrfdk_device_create(&dev, &transport, 0u, 0u) == HACKRFDK_STATUS_OK);
  assert(dev != 0);
  assert(hackrfdk_open(dev) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_open(dev) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_start_rx(dev) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_start_rx(dev) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_start_tx(dev) == HACKRFDK_STATUS_STATE);
  assert(hackrfdk_write_rx_samples(dev, sample, sizeof(sample)) == sizeof(sample));
  assert(hackrfdk_stop_rx(dev) == HACKRFDK_STATUS_OK);

  /* start_rx reinitializes the RX ring so stale bytes are not replayed. */
  assert(hackrfdk_start_rx(dev) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_read_rx_samples(dev, out, sizeof(out)) == 0u);
  assert(hackrfdk_stop_rx(dev) == HACKRFDK_STATUS_OK);

  assert(hackrfdk_write_tx_samples(dev, sample, sizeof(sample)) == sizeof(sample));
  assert(hackrfdk_start_tx(dev) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_start_tx(dev) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_read_tx_samples(dev, out, sizeof(out)) == 0u);
  assert(hackrfdk_stop_tx(dev) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_close(dev) == HACKRFDK_STATUS_OK);
  assert(hackrfdk_close(dev) == HACKRFDK_STATUS_OK);
  assert(mock.cursor == mock.call_count);

  hackrfdk_device_destroy(dev);
}

static void test_transport_error_paths(void) {
  hackrfdk_device_t* dev = 0;

  {
    const mock_call_t calls[] = {
        {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 0, 0, 0, -1, {0}},
    };
    mock_transport_t mock = {calls, sizeof(calls) / sizeof(calls[0]), 0u};
    hackrfdk_transport_t transport = {&mock, mock_control_transfer};

    assert(hackrfdk_device_create(&dev, &transport, 4096u, 4096u) == HACKRFDK_STATUS_OK);
    assert(hackrfdk_open(dev) == HACKRFDK_STATUS_IO);
    assert(mock.cursor == mock.call_count);
    hackrfdk_device_destroy(dev);
    dev = 0;
  }

  {
    const mock_call_t calls[] = {
        {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 0, 0, 0, 0, {0}},
        {false, HACKRFDK_VENDOR_REQUEST_SET_FREQ, 0, 0, 8, 7, {0}},
    };
    mock_transport_t mock = {calls, sizeof(calls) / sizeof(calls[0]), 0u};
    hackrfdk_transport_t transport = {&mock, mock_control_transfer};

    assert(hackrfdk_device_create(&dev, &transport, 4096u, 4096u) == HACKRFDK_STATUS_OK);
    assert(hackrfdk_open(dev) == HACKRFDK_STATUS_OK);
    assert(hackrfdk_set_freq(dev, 915123456ULL) == HACKRFDK_STATUS_IO);
    assert(mock.cursor == mock.call_count);
    hackrfdk_device_destroy(dev);
    dev = 0;
  }

  {
    const mock_call_t calls[] = {
        {false, HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE, 0, 0, 0, 0, {0}},
        {true, HACKRFDK_VENDOR_REQUEST_SET_LNA_GAIN, 0, 32, 1, 1, {0}},
    };
    mock_transport_t mock = {calls, sizeof(calls) / sizeof(calls[0]), 0u};
    hackrfdk_transport_t transport = {&mock, mock_control_transfer};

    assert(hackrfdk_device_create(&dev, &transport, 4096u, 4096u) == HACKRFDK_STATUS_OK);
    assert(hackrfdk_open(dev) == HACKRFDK_STATUS_OK);
    assert(hackrfdk_set_lna_gain(dev, 39u) == HACKRFDK_STATUS_IO);
    assert(mock.cursor == mock.call_count);
    hackrfdk_device_destroy(dev);
    dev = 0;
  }
}

int main(void) {
  test_happy_path();
  test_state_and_argument_validation();
  test_transport_error_paths();
  return 0;
}
