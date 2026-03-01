#include "librtlsdr_driverkit/rtlsdr_driver.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "librtlsdr_driverkit/protocol_helpers.h"

struct rtlsdrdk_device {
  rtlsdrdk_transport_t transport;

  bool opened;
  bool rx_running;

  uint32_t rtl_xtal_hz;
  uint32_t center_freq_hz;
  uint32_t requested_sample_rate_hz;
  uint32_t sample_rate_hz;
  int tuner_gain_mode;
  int tuner_gain_tenth_db;

  uint64_t rx_bytes_written;

  uint8_t* rx_ring_memory;
};

static const uint32_t kDefaultRingCapacity = 8u * 1024u * 1024u;

static int rtlsdrdk_validate(const rtlsdrdk_device_t* device) {
  if (device == 0) {
    return RTLSDRDK_STATUS_BAD_ARG;
  }
  return RTLSDRDK_STATUS_OK;
}

static int rtlsdrdk_require_open(const rtlsdrdk_device_t* device) {
  if (!device->opened) {
    return RTLSDRDK_STATUS_STATE;
  }
  return RTLSDRDK_STATUS_OK;
}

static void rtlsdrdk_reset_rx_ring(rtlsdrdk_device_t* device) {
  rtlsdrdk_ring_layout_t* ring = 0;

  if (device == 0 || device->rx_ring_memory == 0) {
    return;
  }

  ring = (rtlsdrdk_ring_layout_t*)device->rx_ring_memory;
  atomic_store_explicit(&ring->read_offset, 0u, memory_order_relaxed);
  atomic_store_explicit(&ring->write_offset, 0u, memory_order_relaxed);
  rtlsdrdk_ring_reset_counters(device->rx_ring_memory);
  device->rx_bytes_written = 0u;
}

static int rtlsdrdk_transfer(
    rtlsdrdk_device_t* device,
    bool direction_in,
    uint8_t request,
    uint16_t value,
    uint16_t index,
    void* data,
    uint16_t length) {
  int result = 0;

  if (device->transport.control_transfer == 0) {
    return RTLSDRDK_STATUS_OK;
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
    return RTLSDRDK_STATUS_IO;
  }
  if (length > 0u && (uint16_t)result != length) {
    return RTLSDRDK_STATUS_IO;
  }
  return RTLSDRDK_STATUS_OK;
}

static int rtlsdrdk_write_reg(
    rtlsdrdk_device_t* device,
    uint8_t block,
    uint16_t addr,
    uint16_t value,
    uint8_t len) {
  uint8_t data[2] = {0u, 0u};
  rtlsdrdk_encode_register_value(value, len, data);
  return rtlsdrdk_transfer(
      device,
      false,
      0u,
      addr,
      rtlsdrdk_make_block_index(block, true),
      data,
      len);
}

static int rtlsdrdk_demod_read_reg(
    rtlsdrdk_device_t* device,
    uint8_t page,
    uint16_t addr,
    uint8_t len,
    uint8_t* out_data) {
  return rtlsdrdk_transfer(
      device,
      true,
      0u,
      rtlsdrdk_make_demod_address(addr),
      rtlsdrdk_make_demod_index(page, false),
      out_data,
      len);
}

static int rtlsdrdk_demod_write_reg(
    rtlsdrdk_device_t* device,
    uint8_t page,
    uint16_t addr,
    uint16_t value,
    uint8_t len) {
  int status = RTLSDRDK_STATUS_OK;
  uint8_t data[2] = {0u, 0u};
  uint8_t flush = 0u;

  rtlsdrdk_encode_register_value(value, len, data);
  status = rtlsdrdk_transfer(
      device,
      false,
      0u,
      rtlsdrdk_make_demod_address(addr),
      rtlsdrdk_make_demod_index(page, true),
      data,
      len);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  /* Mirrors librtlsdr's follow-up read to synchronize demod writes. */
  return rtlsdrdk_demod_read_reg(device, 0x0au, 0x01u, 1u, &flush);
}

static int rtlsdrdk_init_baseband(rtlsdrdk_device_t* device) {
  int status = RTLSDRDK_STATUS_OK;
  unsigned int i = 0u;

  status = rtlsdrdk_write_reg(device, RTLSDRDK_BLOCK_USB, RTLSDRDK_USB_SYSCTL, 0x09u, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_write_reg(device, RTLSDRDK_BLOCK_USB, RTLSDRDK_USB_EPA_MAXPKT, 0x0002u, 2u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_write_reg(device, RTLSDRDK_BLOCK_USB, RTLSDRDK_USB_EPA_CTL, 0x1002u, 2u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  status = rtlsdrdk_write_reg(device, RTLSDRDK_BLOCK_SYS, RTLSDRDK_SYS_DEMOD_CTL_1, 0x22u, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_write_reg(device, RTLSDRDK_BLOCK_SYS, RTLSDRDK_SYS_DEMOD_CTL, 0xe8u, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  status = rtlsdrdk_demod_write_reg(device, 1u, 0x01u, 0x14u, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_demod_write_reg(device, 1u, 0x01u, 0x10u, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_demod_write_reg(device, 1u, 0x15u, 0x00u, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_demod_write_reg(device, 1u, 0x16u, 0x0000u, 2u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  for (i = 0u; i < 6u; ++i) {
    status = rtlsdrdk_demod_write_reg(device, 1u, (uint16_t)(0x16u + i), 0x00u, 1u);
    if (status != RTLSDRDK_STATUS_OK) {
      return status;
    }
  }

  status = rtlsdrdk_demod_write_reg(device, 0u, 0x19u, 0x05u, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_demod_write_reg(device, 1u, 0x93u, 0xf0u, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_demod_write_reg(device, 1u, 0x94u, 0x0fu, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_demod_write_reg(device, 1u, 0x11u, 0x00u, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_demod_write_reg(device, 1u, 0x04u, 0x00u, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_demod_write_reg(device, 0u, 0x61u, 0x60u, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_demod_write_reg(device, 0u, 0x06u, 0x80u, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_demod_write_reg(device, 1u, 0xb1u, 0x1bu, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  return rtlsdrdk_demod_write_reg(device, 0u, 0x0du, 0x83u, 1u);
}

static int rtlsdrdk_deinit_baseband(rtlsdrdk_device_t* device) {
  return rtlsdrdk_write_reg(device, RTLSDRDK_BLOCK_SYS, RTLSDRDK_SYS_DEMOD_CTL, 0x20u, 1u);
}

int rtlsdrdk_device_create(
    rtlsdrdk_device_t** out_device,
    const rtlsdrdk_transport_t* transport,
    uint32_t rx_capacity_bytes) {
  rtlsdrdk_device_t* device = 0;
  size_t rx_bytes = 0u;

  if (out_device == 0 || transport == 0) {
    return RTLSDRDK_STATUS_BAD_ARG;
  }
  if (rx_capacity_bytes == 0u) {
    rx_capacity_bytes = kDefaultRingCapacity;
  }

  device = (rtlsdrdk_device_t*)calloc(1u, sizeof(*device));
  if (device == 0) {
    return RTLSDRDK_STATUS_NOMEM;
  }

  rx_bytes = rtlsdrdk_ring_required_bytes(rx_capacity_bytes);
  device->rx_ring_memory = (uint8_t*)calloc(1u, rx_bytes);
  if (device->rx_ring_memory == 0) {
    free(device);
    return RTLSDRDK_STATUS_NOMEM;
  }

  device->transport = *transport;
  device->rtl_xtal_hz = RTLSDRDK_DEF_RTL_XTAL_FREQ;
  rtlsdrdk_ring_init(device->rx_ring_memory, rx_capacity_bytes);

  *out_device = device;
  return RTLSDRDK_STATUS_OK;
}

void rtlsdrdk_device_destroy(rtlsdrdk_device_t* device) {
  if (device == 0) {
    return;
  }
  free(device->rx_ring_memory);
  free(device);
}

int rtlsdrdk_open(rtlsdrdk_device_t* device) {
  int status = rtlsdrdk_validate(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  if (device->opened) {
    return RTLSDRDK_STATUS_OK;
  }

  status = rtlsdrdk_init_baseband(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  rtlsdrdk_reset_rx_ring(device);
  device->opened = true;
  return RTLSDRDK_STATUS_OK;
}

int rtlsdrdk_close(rtlsdrdk_device_t* device) {
  int status = rtlsdrdk_validate(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  if (!device->opened) {
    return RTLSDRDK_STATUS_OK;
  }

  status = rtlsdrdk_stop_rx(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  status = rtlsdrdk_deinit_baseband(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  device->rx_running = false;
  device->opened = false;
  return RTLSDRDK_STATUS_OK;
}

int rtlsdrdk_set_center_freq(rtlsdrdk_device_t* device, uint32_t freq_hz) {
  int status = rtlsdrdk_validate(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_require_open(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  if (device->transport.tuner_set_center_freq == 0) {
    return RTLSDRDK_STATUS_STATE;
  }

  {
    int tuner_status = device->transport.tuner_set_center_freq(device->transport.ctx, freq_hz);
    if (tuner_status < 0) {
      return RTLSDRDK_STATUS_IO;
    }
  }

  device->center_freq_hz = freq_hz;
  return RTLSDRDK_STATUS_OK;
}

int rtlsdrdk_set_sample_rate(rtlsdrdk_device_t* device, uint32_t sample_rate_hz) {
  int status = RTLSDRDK_STATUS_OK;
  rtlsdrdk_sample_rate_config_t config = {0};

  status = rtlsdrdk_validate(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_require_open(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  if (!rtlsdrdk_compute_sample_rate(device->rtl_xtal_hz, sample_rate_hz, &config)) {
    return RTLSDRDK_STATUS_BAD_ARG;
  }

  status = rtlsdrdk_demod_write_reg(device, 1u, 0x9fu, config.register_9f, 2u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_demod_write_reg(device, 1u, 0xa1u, config.register_a1, 2u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  /* reset demod: soft reset pulse */
  status = rtlsdrdk_demod_write_reg(device, 1u, 0x01u, 0x14u, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_demod_write_reg(device, 1u, 0x01u, 0x10u, 1u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  device->requested_sample_rate_hz = sample_rate_hz;
  device->sample_rate_hz = config.actual_hz;
  return RTLSDRDK_STATUS_OK;
}

int rtlsdrdk_set_tuner_gain_mode(rtlsdrdk_device_t* device, int manual_mode) {
  int status = rtlsdrdk_validate(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_require_open(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  if (device->transport.tuner_set_gain_mode == 0) {
    return RTLSDRDK_STATUS_STATE;
  }

  {
    int tuner_status = device->transport.tuner_set_gain_mode(device->transport.ctx, manual_mode);
    if (tuner_status < 0) {
      return RTLSDRDK_STATUS_IO;
    }
  }

  device->tuner_gain_mode = manual_mode;
  return RTLSDRDK_STATUS_OK;
}

int rtlsdrdk_set_tuner_gain(rtlsdrdk_device_t* device, int gain_tenth_db) {
  int status = rtlsdrdk_validate(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_require_open(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  if (device->transport.tuner_set_gain == 0) {
    return RTLSDRDK_STATUS_STATE;
  }

  {
    int tuner_status = device->transport.tuner_set_gain(device->transport.ctx, gain_tenth_db);
    if (tuner_status < 0) {
      return RTLSDRDK_STATUS_IO;
    }
  }

  device->tuner_gain_tenth_db = gain_tenth_db;
  return RTLSDRDK_STATUS_OK;
}

uint32_t rtlsdrdk_get_center_freq(const rtlsdrdk_device_t* device) {
  if (device == 0) {
    return 0u;
  }
  return device->center_freq_hz;
}

uint32_t rtlsdrdk_get_sample_rate(const rtlsdrdk_device_t* device) {
  if (device == 0) {
    return 0u;
  }
  return device->sample_rate_hz;
}

int rtlsdrdk_get_tuner_gain_mode(const rtlsdrdk_device_t* device) {
  if (device == 0) {
    return 0;
  }
  return device->tuner_gain_mode;
}

int rtlsdrdk_get_tuner_gain(const rtlsdrdk_device_t* device) {
  if (device == 0) {
    return 0;
  }
  return device->tuner_gain_tenth_db;
}

int rtlsdrdk_reset_buffer(rtlsdrdk_device_t* device) {
  int status = rtlsdrdk_validate(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_require_open(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  status = rtlsdrdk_write_reg(
      device,
      RTLSDRDK_BLOCK_USB,
      RTLSDRDK_USB_EPA_CTL,
      0x1002u,
      2u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  status = rtlsdrdk_write_reg(
      device,
      RTLSDRDK_BLOCK_USB,
      RTLSDRDK_USB_EPA_CTL,
      0x0000u,
      2u);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  rtlsdrdk_reset_rx_ring(device);
  return RTLSDRDK_STATUS_OK;
}

int rtlsdrdk_start_rx(rtlsdrdk_device_t* device) {
  int status = rtlsdrdk_validate(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_require_open(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  if (device->rx_running) {
    return RTLSDRDK_STATUS_OK;
  }

  status = rtlsdrdk_reset_buffer(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }

  device->rx_running = true;
  return RTLSDRDK_STATUS_OK;
}

int rtlsdrdk_stop_rx(rtlsdrdk_device_t* device) {
  int status = rtlsdrdk_validate(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  status = rtlsdrdk_require_open(device);
  if (status != RTLSDRDK_STATUS_OK) {
    return status;
  }
  if (!device->rx_running) {
    return RTLSDRDK_STATUS_OK;
  }
  device->rx_running = false;
  return RTLSDRDK_STATUS_OK;
}

size_t rtlsdrdk_write_rx_samples(rtlsdrdk_device_t* device, const void* src, size_t byte_count) {
  size_t written = 0u;
  if (device == 0 || device->rx_ring_memory == 0 || !device->rx_running) {
    return 0u;
  }
  written = rtlsdrdk_ring_write(device->rx_ring_memory, src, byte_count);
  device->rx_bytes_written += (uint64_t)written;
  return written;
}

size_t rtlsdrdk_read_rx_samples(rtlsdrdk_device_t* device, void* dst, size_t byte_count) {
  if (device == 0 || device->rx_ring_memory == 0) {
    return 0u;
  }
  return rtlsdrdk_ring_read(device->rx_ring_memory, dst, byte_count);
}

int rtlsdrdk_get_stats(const rtlsdrdk_device_t* device, rtlsdrdk_stream_stats_t* out_stats) {
  const rtlsdrdk_ring_layout_t* ring = 0;

  if (device == 0 || out_stats == 0) {
    return RTLSDRDK_STATUS_BAD_ARG;
  }

  ring = (const rtlsdrdk_ring_layout_t*)device->rx_ring_memory;
  memset(out_stats, 0, sizeof(*out_stats));
  out_stats->rx_bytes_written = device->rx_bytes_written;
  if (ring != 0) {
    out_stats->rx_dropped_bytes =
        atomic_load_explicit(&ring->dropped_bytes, memory_order_relaxed);
    out_stats->rx_overrun_events =
        atomic_load_explicit(&ring->overrun_events, memory_order_relaxed);
  }
  return RTLSDRDK_STATUS_OK;
}

const void* rtlsdrdk_get_rx_ring_memory(const rtlsdrdk_device_t* device) {
  if (device == 0) {
    return 0;
  }
  return device->rx_ring_memory;
}
