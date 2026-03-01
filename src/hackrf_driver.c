#include "libhackrf_driverkit/hackrf_driver.h"

#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "libhackrf_driverkit/protocol_helpers.h"

struct hackrfdk_device {
  hackrfdk_transport_t transport;

  bool opened;
  bool rx_running;
  bool tx_running;

  uint64_t freq_hz;
  uint32_t sample_rate_hz;
  uint32_t sample_rate_divider;
  uint32_t lna_gain_db;
  uint32_t vga_gain_db;
  uint32_t txvga_gain_db;
  bool amp_enabled;
  bool antenna_enabled;

  uint64_t rx_bytes_written;
  uint64_t tx_bytes_read;

  uint8_t* rx_ring_memory;
  uint8_t* tx_ring_memory;
};

static const uint32_t kDefaultRingCapacity = 8u * 1024u * 1024u;

static bool hackrfdk_capacity_valid(uint32_t capacity_bytes) {
  return capacity_bytes >= 2u;
}

static uint32_t hackrfdk_ring_capacity(const uint8_t* memory) {
  const hackrfdk_ring_layout_t* ring = (const hackrfdk_ring_layout_t*)memory;
  if (ring == 0) {
    return 0u;
  }
  return ring->capacity_bytes;
}

static bool hackrfdk_ring_allocation_valid(uint32_t capacity_bytes) {
  return (size_t)capacity_bytes <= (SIZE_MAX - sizeof(hackrfdk_ring_layout_t));
}

static int hackrfdk_validate_device(const hackrfdk_device_t* device) {
  if (device == 0) {
    return HACKRFDK_STATUS_BAD_ARG;
  }
  return HACKRFDK_STATUS_OK;
}

static int hackrfdk_transfer(
    hackrfdk_device_t* device,
    bool direction_in,
    uint8_t request,
    uint16_t value,
    uint16_t index,
    void* data,
    uint16_t length) {
  int result = 0;

  if (device->transport.control_transfer == 0) {
    return HACKRFDK_STATUS_STATE;
  }

  result = device->transport.control_transfer(
      device->transport.ctx,
      direction_in,
      request,
      value,
      index,
      data,
      length);

  if (result < 0) {
    return HACKRFDK_STATUS_IO;
  }

  if (length > 0 && (uint16_t)result != length) {
    return HACKRFDK_STATUS_IO;
  }

  return HACKRFDK_STATUS_OK;
}

static int hackrfdk_set_mode(hackrfdk_device_t* device, uint16_t mode) {
  return hackrfdk_transfer(
      device,
      false,
      HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE,
      mode,
      0u,
      0,
      0u);
}

int hackrfdk_device_create(
    hackrfdk_device_t** out_device,
    const hackrfdk_transport_t* transport,
    uint32_t rx_capacity_bytes,
    uint32_t tx_capacity_bytes) {
  hackrfdk_device_t* device = 0;
  size_t rx_bytes = 0;
  size_t tx_bytes = 0;

  if (out_device == 0 || transport == 0) {
    return HACKRFDK_STATUS_BAD_ARG;
  }
  *out_device = 0;

  if (rx_capacity_bytes == 0u) {
    rx_capacity_bytes = kDefaultRingCapacity;
  }
  if (tx_capacity_bytes == 0u) {
    tx_capacity_bytes = kDefaultRingCapacity;
  }
  if (!hackrfdk_capacity_valid(rx_capacity_bytes) ||
      !hackrfdk_capacity_valid(tx_capacity_bytes)) {
    return HACKRFDK_STATUS_BAD_ARG;
  }
  if (!hackrfdk_ring_allocation_valid(rx_capacity_bytes) ||
      !hackrfdk_ring_allocation_valid(tx_capacity_bytes)) {
    return HACKRFDK_STATUS_BAD_ARG;
  }

  device = (hackrfdk_device_t*)calloc(1u, sizeof(*device));
  if (device == 0) {
    return HACKRFDK_STATUS_NOMEM;
  }

  rx_bytes = hackrfdk_ring_required_bytes(rx_capacity_bytes);
  tx_bytes = hackrfdk_ring_required_bytes(tx_capacity_bytes);
  if (rx_bytes == 0u || tx_bytes == 0u) {
    free(device);
    return HACKRFDK_STATUS_BAD_ARG;
  }

  device->rx_ring_memory = (uint8_t*)calloc(1u, rx_bytes);
  device->tx_ring_memory = (uint8_t*)calloc(1u, tx_bytes);
  if (device->rx_ring_memory == 0 || device->tx_ring_memory == 0) {
    hackrfdk_device_destroy(device);
    return HACKRFDK_STATUS_NOMEM;
  }

  device->transport = *transport;
  hackrfdk_ring_init(device->rx_ring_memory, rx_capacity_bytes);
  hackrfdk_ring_init(device->tx_ring_memory, tx_capacity_bytes);

  *out_device = device;
  return HACKRFDK_STATUS_OK;
}

void hackrfdk_device_destroy(hackrfdk_device_t* device) {
  if (device == 0) {
    return;
  }
  free(device->rx_ring_memory);
  free(device->tx_ring_memory);
  free(device);
}

int hackrfdk_open(hackrfdk_device_t* device) {
  int status = hackrfdk_validate_device(device);
  uint32_t rx_capacity = 0u;
  uint32_t tx_capacity = 0u;

  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }
  if (device->opened) {
    return HACKRFDK_STATUS_OK;
  }

  status = hackrfdk_set_mode(device, HACKRFDK_TRANSCEIVER_MODE_OFF);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }

  rx_capacity = hackrfdk_ring_capacity(device->rx_ring_memory);
  tx_capacity = hackrfdk_ring_capacity(device->tx_ring_memory);
  if (rx_capacity > 0u) {
    hackrfdk_ring_init(device->rx_ring_memory, rx_capacity);
  }
  if (tx_capacity > 0u) {
    hackrfdk_ring_init(device->tx_ring_memory, tx_capacity);
  }
  device->rx_running = false;
  device->tx_running = false;
  device->rx_bytes_written = 0u;
  device->tx_bytes_read = 0u;

  device->opened = true;
  return HACKRFDK_STATUS_OK;
}

int hackrfdk_close(hackrfdk_device_t* device) {
  int status = hackrfdk_validate_device(device);

  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }
  if (!device->opened) {
    return HACKRFDK_STATUS_OK;
  }

  (void)hackrfdk_stop_rx(device);
  (void)hackrfdk_stop_tx(device);

  status = hackrfdk_set_mode(device, HACKRFDK_TRANSCEIVER_MODE_OFF);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }

  device->rx_running = false;
  device->tx_running = false;
  device->opened = false;
  return HACKRFDK_STATUS_OK;
}

int hackrfdk_set_freq(hackrfdk_device_t* device, uint64_t freq_hz) {
  int status = HACKRFDK_STATUS_OK;
  hackrfdk_set_freq_params_le_t params = {0};

  status = hackrfdk_validate_device(device);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }
  if (!device->opened) {
    return HACKRFDK_STATUS_STATE;
  }

  if (!hackrfdk_encode_set_freq(freq_hz, &params)) {
    return HACKRFDK_STATUS_BAD_ARG;
  }

  status = hackrfdk_transfer(
      device,
      false,
      HACKRFDK_VENDOR_REQUEST_SET_FREQ,
      0u,
      0u,
      &params,
      (uint16_t)sizeof(params));
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }

  device->freq_hz = freq_hz;
  return HACKRFDK_STATUS_OK;
}

int hackrfdk_set_sample_rate_manual(hackrfdk_device_t* device, uint32_t freq_hz, uint32_t divider) {
  int status = HACKRFDK_STATUS_OK;
  hackrfdk_set_sample_rate_params_le_t params = {0};

  status = hackrfdk_validate_device(device);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }
  if (!device->opened) {
    return HACKRFDK_STATUS_STATE;
  }

  if (!hackrfdk_encode_set_sample_rate(freq_hz, divider, &params)) {
    return HACKRFDK_STATUS_BAD_ARG;
  }

  status = hackrfdk_transfer(
      device,
      false,
      HACKRFDK_VENDOR_REQUEST_SAMPLE_RATE_SET,
      0u,
      0u,
      &params,
      (uint16_t)sizeof(params));
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }

  device->sample_rate_hz = freq_hz;
  device->sample_rate_divider = divider;
  return HACKRFDK_STATUS_OK;
}

int hackrfdk_set_lna_gain(hackrfdk_device_t* device, uint32_t gain_db) {
  int status = HACKRFDK_STATUS_OK;
  uint8_t retval = 0u;
  uint32_t normalized = 0u;

  status = hackrfdk_validate_device(device);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }
  if (!device->opened) {
    return HACKRFDK_STATUS_STATE;
  }

  normalized = hackrfdk_normalize_lna_gain(gain_db);
  status = hackrfdk_transfer(
      device,
      true,
      HACKRFDK_VENDOR_REQUEST_SET_LNA_GAIN,
      0u,
      (uint16_t)normalized,
      &retval,
      1u);
  if (status != HACKRFDK_STATUS_OK || retval == 0u) {
    return HACKRFDK_STATUS_IO;
  }

  device->lna_gain_db = normalized;
  return HACKRFDK_STATUS_OK;
}

int hackrfdk_set_vga_gain(hackrfdk_device_t* device, uint32_t gain_db) {
  int status = HACKRFDK_STATUS_OK;
  uint8_t retval = 0u;
  uint32_t normalized = 0u;

  status = hackrfdk_validate_device(device);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }
  if (!device->opened) {
    return HACKRFDK_STATUS_STATE;
  }

  normalized = hackrfdk_normalize_vga_gain(gain_db);
  status = hackrfdk_transfer(
      device,
      true,
      HACKRFDK_VENDOR_REQUEST_SET_VGA_GAIN,
      0u,
      (uint16_t)normalized,
      &retval,
      1u);
  if (status != HACKRFDK_STATUS_OK || retval == 0u) {
    return HACKRFDK_STATUS_IO;
  }

  device->vga_gain_db = normalized;
  return HACKRFDK_STATUS_OK;
}

int hackrfdk_set_txvga_gain(hackrfdk_device_t* device, uint32_t gain_db) {
  int status = HACKRFDK_STATUS_OK;
  uint8_t retval = 0u;
  uint32_t normalized = 0u;

  status = hackrfdk_validate_device(device);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }
  if (!device->opened) {
    return HACKRFDK_STATUS_STATE;
  }

  normalized = hackrfdk_normalize_txvga_gain(gain_db);
  status = hackrfdk_transfer(
      device,
      true,
      HACKRFDK_VENDOR_REQUEST_SET_TXVGA_GAIN,
      0u,
      (uint16_t)normalized,
      &retval,
      1u);
  if (status != HACKRFDK_STATUS_OK || retval == 0u) {
    return HACKRFDK_STATUS_IO;
  }

  device->txvga_gain_db = normalized;
  return HACKRFDK_STATUS_OK;
}

int hackrfdk_set_amp_enable(hackrfdk_device_t* device, bool enabled) {
  int status = hackrfdk_validate_device(device);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }
  if (!device->opened) {
    return HACKRFDK_STATUS_STATE;
  }

  status = hackrfdk_transfer(
      device,
      false,
      HACKRFDK_VENDOR_REQUEST_AMP_ENABLE,
      enabled ? 1u : 0u,
      0u,
      0,
      0u);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }

  device->amp_enabled = enabled;
  return HACKRFDK_STATUS_OK;
}

int hackrfdk_set_antenna_enable(hackrfdk_device_t* device, bool enabled) {
  int status = hackrfdk_validate_device(device);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }
  if (!device->opened) {
    return HACKRFDK_STATUS_STATE;
  }

  status = hackrfdk_transfer(
      device,
      false,
      HACKRFDK_VENDOR_REQUEST_ANTENNA_ENABLE,
      enabled ? 1u : 0u,
      0u,
      0,
      0u);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }

  device->antenna_enabled = enabled;
  return HACKRFDK_STATUS_OK;
}

int hackrfdk_start_rx(hackrfdk_device_t* device) {
  int status = hackrfdk_validate_device(device);
  uint32_t capacity = 0u;

  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }
  if (!device->opened) {
    return HACKRFDK_STATUS_STATE;
  }
  if (device->tx_running) {
    return HACKRFDK_STATUS_STATE;
  }
  if (device->rx_running) {
    return HACKRFDK_STATUS_OK;
  }

  capacity = hackrfdk_ring_capacity(device->rx_ring_memory);
  if (capacity > 0u) {
    hackrfdk_ring_init(device->rx_ring_memory, capacity);
  }

  status = hackrfdk_set_mode(device, HACKRFDK_TRANSCEIVER_MODE_RECEIVE);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }

  device->rx_running = true;
  return HACKRFDK_STATUS_OK;
}

int hackrfdk_stop_rx(hackrfdk_device_t* device) {
  int status = hackrfdk_validate_device(device);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }
  if (!device->opened) {
    return HACKRFDK_STATUS_STATE;
  }
  if (!device->rx_running) {
    return HACKRFDK_STATUS_OK;
  }

  status = hackrfdk_set_mode(device, HACKRFDK_TRANSCEIVER_MODE_OFF);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }

  device->rx_running = false;
  return HACKRFDK_STATUS_OK;
}

int hackrfdk_start_tx(hackrfdk_device_t* device) {
  int status = hackrfdk_validate_device(device);
  uint32_t capacity = 0u;

  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }
  if (!device->opened) {
    return HACKRFDK_STATUS_STATE;
  }
  if (device->rx_running) {
    return HACKRFDK_STATUS_STATE;
  }
  if (device->tx_running) {
    return HACKRFDK_STATUS_OK;
  }

  capacity = hackrfdk_ring_capacity(device->tx_ring_memory);
  if (capacity > 0u) {
    hackrfdk_ring_init(device->tx_ring_memory, capacity);
  }

  status = hackrfdk_set_mode(device, HACKRFDK_TRANSCEIVER_MODE_TRANSMIT);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }

  device->tx_running = true;
  return HACKRFDK_STATUS_OK;
}

int hackrfdk_stop_tx(hackrfdk_device_t* device) {
  int status = hackrfdk_validate_device(device);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }
  if (!device->opened) {
    return HACKRFDK_STATUS_STATE;
  }
  if (!device->tx_running) {
    return HACKRFDK_STATUS_OK;
  }

  status = hackrfdk_set_mode(device, HACKRFDK_TRANSCEIVER_MODE_OFF);
  if (status != HACKRFDK_STATUS_OK) {
    return status;
  }

  device->tx_running = false;
  return HACKRFDK_STATUS_OK;
}

size_t hackrfdk_write_rx_samples(hackrfdk_device_t* device, const void* src, size_t byte_count) {
  size_t written = 0u;
  if (device == 0 || device->rx_ring_memory == 0 || !device->rx_running) {
    return 0u;
  }

  written = hackrfdk_ring_write(device->rx_ring_memory, src, byte_count);
  device->rx_bytes_written += (uint64_t)written;
  return written;
}

size_t hackrfdk_read_rx_samples(hackrfdk_device_t* device, void* dst, size_t byte_count) {
  if (device == 0 || device->rx_ring_memory == 0) {
    return 0u;
  }
  return hackrfdk_ring_read(device->rx_ring_memory, dst, byte_count);
}

size_t hackrfdk_write_tx_samples(hackrfdk_device_t* device, const void* src, size_t byte_count) {
  if (device == 0 || device->tx_ring_memory == 0) {
    return 0u;
  }
  return hackrfdk_ring_write(device->tx_ring_memory, src, byte_count);
}

size_t hackrfdk_read_tx_samples(hackrfdk_device_t* device, void* dst, size_t byte_count) {
  size_t read = 0u;
  if (device == 0 || device->tx_ring_memory == 0 || !device->tx_running) {
    return 0u;
  }

  read = hackrfdk_ring_read(device->tx_ring_memory, dst, byte_count);
  device->tx_bytes_read += (uint64_t)read;
  return read;
}

int hackrfdk_get_stats(const hackrfdk_device_t* device, hackrfdk_stream_stats_t* out_stats) {
  const hackrfdk_ring_layout_t* rx_ring = 0;
  const hackrfdk_ring_layout_t* tx_ring = 0;

  if (device == 0 || out_stats == 0) {
    return HACKRFDK_STATUS_BAD_ARG;
  }

  rx_ring = (const hackrfdk_ring_layout_t*)device->rx_ring_memory;
  tx_ring = (const hackrfdk_ring_layout_t*)device->tx_ring_memory;

  memset(out_stats, 0, sizeof(*out_stats));
  out_stats->rx_bytes_written = device->rx_bytes_written;
  out_stats->tx_bytes_read = device->tx_bytes_read;

  if (rx_ring != 0) {
    out_stats->rx_dropped_bytes =
        atomic_load_explicit(&rx_ring->dropped_bytes, memory_order_relaxed);
    out_stats->rx_overrun_events =
        atomic_load_explicit(&rx_ring->overrun_events, memory_order_relaxed);
  }
  if (tx_ring != 0) {
    out_stats->tx_underrun_events =
        atomic_load_explicit(&tx_ring->underrun_events, memory_order_relaxed);
  }

  return HACKRFDK_STATUS_OK;
}

const void* hackrfdk_get_rx_ring_memory(const hackrfdk_device_t* device) {
  if (device == 0) {
    return 0;
  }
  return device->rx_ring_memory;
}

const void* hackrfdk_get_tx_ring_memory(const hackrfdk_device_t* device) {
  if (device == 0) {
    return 0;
  }
  return device->tx_ring_memory;
}
