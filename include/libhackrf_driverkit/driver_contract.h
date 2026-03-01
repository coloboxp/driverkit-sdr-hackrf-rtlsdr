#ifndef LIBHACKRF_DRIVERKIT_DRIVER_CONTRACT_H
#define LIBHACKRF_DRIVERKIT_DRIVER_CONTRACT_H

#include <stdatomic.h>
#include <stdint.h>

enum {
  HACKRFDK_USB_VENDOR_ID = 0x1D50,
  HACKRFDK_USB_PRODUCT_ID_HACKRF_ONE = 0x6089,
};

enum {
  HACKRFDK_USB_CONFIGURATION = 1,
  HACKRFDK_USB_INTERFACE = 0,
};

enum {
  HACKRFDK_RX_ENDPOINT = 0x81,
  HACKRFDK_TX_ENDPOINT = 0x02,
};

enum {
  HACKRFDK_TRANSFER_COUNT = 4,
  HACKRFDK_TRANSFER_BUFFER_SIZE = 262144,
};

typedef enum hackrfdk_vendor_request {
  HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE = 1,
  HACKRFDK_VENDOR_REQUEST_SAMPLE_RATE_SET = 6,
  HACKRFDK_VENDOR_REQUEST_SET_FREQ = 16,
  HACKRFDK_VENDOR_REQUEST_AMP_ENABLE = 17,
  HACKRFDK_VENDOR_REQUEST_SET_LNA_GAIN = 19,
  HACKRFDK_VENDOR_REQUEST_SET_VGA_GAIN = 20,
  HACKRFDK_VENDOR_REQUEST_SET_TXVGA_GAIN = 21,
  HACKRFDK_VENDOR_REQUEST_ANTENNA_ENABLE = 23,
} hackrfdk_vendor_request_t;

typedef enum hackrfdk_transceiver_mode {
  HACKRFDK_TRANSCEIVER_MODE_OFF = 0,
  HACKRFDK_TRANSCEIVER_MODE_RECEIVE = 1,
  HACKRFDK_TRANSCEIVER_MODE_TRANSMIT = 2,
  HACKRFDK_TRANSCEIVER_MODE_SS = 3,
} hackrfdk_transceiver_mode_t;

typedef enum hackrfdk_method_selector {
  HACKRFDK_METHOD_OPEN = 0,
  HACKRFDK_METHOD_CLOSE = 1,
  HACKRFDK_METHOD_SET_FREQ = 2,
  HACKRFDK_METHOD_SET_SAMPLE_RATE = 3,
  HACKRFDK_METHOD_SET_LNA_GAIN = 4,
  HACKRFDK_METHOD_SET_VGA_GAIN = 5,
  HACKRFDK_METHOD_SET_TXVGA_GAIN = 6,
  HACKRFDK_METHOD_SET_AMP_ENABLE = 7,
  HACKRFDK_METHOD_SET_ANTENNA_ENABLE = 8,
  HACKRFDK_METHOD_START_RX = 9,
  HACKRFDK_METHOD_STOP_RX = 10,
  HACKRFDK_METHOD_START_TX = 11,
  HACKRFDK_METHOD_STOP_TX = 12,
  HACKRFDK_METHOD_GET_STATS = 13,
  HACKRFDK_METHOD_COUNT = 14,
} hackrfdk_method_selector_t;

typedef enum hackrfdk_memory_type {
  HACKRFDK_MEMORY_TYPE_RX_RING = 1,
  HACKRFDK_MEMORY_TYPE_TX_RING = 2,
} hackrfdk_memory_type_t;

typedef struct hackrfdk_set_freq_params_le {
  uint32_t freq_mhz_le;
  uint32_t freq_hz_le;
} hackrfdk_set_freq_params_le_t;

typedef struct hackrfdk_set_sample_rate_params_le {
  uint32_t freq_hz_le;
  uint32_t divider_le;
} hackrfdk_set_sample_rate_params_le_t;

typedef struct hackrfdk_stream_stats {
  uint64_t rx_bytes_written;
  uint64_t rx_dropped_bytes;
  uint64_t rx_overrun_events;
  uint64_t tx_bytes_read;
  uint64_t tx_underrun_events;
} hackrfdk_stream_stats_t;

/*
 * Shared-memory ring layout used for both RX and TX mappings.
 * Producer and consumer should each own one direction of index updates.
 */
typedef struct hackrfdk_ring_layout {
  uint32_t capacity_bytes;
  _Atomic uint32_t write_offset;
  _Atomic uint32_t read_offset;
  _Atomic uint64_t dropped_bytes;
  _Atomic uint64_t overrun_events;
  _Atomic uint64_t underrun_events;
  uint8_t reserved[32];
  uint8_t data[];
} hackrfdk_ring_layout_t;

#endif /* LIBHACKRF_DRIVERKIT_DRIVER_CONTRACT_H */
