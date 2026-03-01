#ifndef LIBRTLSDR_DRIVERKIT_DRIVER_CONTRACT_H
#define LIBRTLSDR_DRIVERKIT_DRIVER_CONTRACT_H

#include <stdatomic.h>
#include <stdint.h>

enum {
  RTLSDRDK_USB_VENDOR_ID_REALTEK = 0x0BDA,
  RTLSDRDK_USB_PRODUCT_ID_2832 = 0x2832,
  RTLSDRDK_USB_PRODUCT_ID_2838 = 0x2838,
};

enum {
  RTLSDRDK_USB_INTERFACE = 0,
  RTLSDRDK_RX_ENDPOINT = 0x81,
};

enum {
  RTLSDRDK_TRANSFER_COUNT = 15,
  RTLSDRDK_TRANSFER_BUFFER_SIZE = 16 * 32 * 512,
};

enum {
  RTLSDRDK_DEF_RTL_XTAL_FREQ = 28800000u,
};

typedef enum rtlsdrdk_method_selector {
  RTLSDRDK_METHOD_OPEN = 0,
  RTLSDRDK_METHOD_CLOSE = 1,
  RTLSDRDK_METHOD_SET_CENTER_FREQ = 2,
  RTLSDRDK_METHOD_SET_SAMPLE_RATE = 3,
  RTLSDRDK_METHOD_SET_TUNER_GAIN_MODE = 4,
  RTLSDRDK_METHOD_SET_TUNER_GAIN = 5,
  RTLSDRDK_METHOD_RESET_BUFFER = 6,
  RTLSDRDK_METHOD_START_RX = 7,
  RTLSDRDK_METHOD_STOP_RX = 8,
  RTLSDRDK_METHOD_GET_STATS = 9,
  RTLSDRDK_METHOD_COUNT = 10,
} rtlsdrdk_method_selector_t;

typedef enum rtlsdrdk_memory_type {
  RTLSDRDK_MEMORY_TYPE_RX_RING = 1,
} rtlsdrdk_memory_type_t;

typedef enum rtlsdrdk_block {
  RTLSDRDK_BLOCK_DEMOD = 0,
  RTLSDRDK_BLOCK_USB = 1,
  RTLSDRDK_BLOCK_SYS = 2,
  RTLSDRDK_BLOCK_TUNER = 3,
  RTLSDRDK_BLOCK_ROM = 4,
  RTLSDRDK_BLOCK_IR = 5,
  RTLSDRDK_BLOCK_IIC = 6,
} rtlsdrdk_block_t;

typedef enum rtlsdrdk_usb_reg {
  RTLSDRDK_USB_SYSCTL = 0x2000,
  RTLSDRDK_USB_EPA_CTL = 0x2148,
  RTLSDRDK_USB_EPA_MAXPKT = 0x2158,
} rtlsdrdk_usb_reg_t;

typedef enum rtlsdrdk_sys_reg {
  RTLSDRDK_SYS_DEMOD_CTL = 0x3000,
  RTLSDRDK_SYS_DEMOD_CTL_1 = 0x300b,
} rtlsdrdk_sys_reg_t;

typedef struct rtlsdrdk_sample_rate_config {
  uint32_t requested_hz;
  uint32_t actual_hz;
  uint32_t rsamp_ratio;
  uint16_t register_9f;
  uint16_t register_a1;
} rtlsdrdk_sample_rate_config_t;

typedef struct rtlsdrdk_stream_stats {
  uint64_t rx_bytes_written;
  uint64_t rx_dropped_bytes;
  uint64_t rx_overrun_events;
} rtlsdrdk_stream_stats_t;

typedef struct rtlsdrdk_ring_layout {
  uint32_t capacity_bytes;
  _Atomic uint32_t write_offset;
  _Atomic uint32_t read_offset;
  _Atomic uint64_t dropped_bytes;
  _Atomic uint64_t overrun_events;
  uint8_t reserved[48];
  uint8_t data[];
} rtlsdrdk_ring_layout_t;

#endif /* LIBRTLSDR_DRIVERKIT_DRIVER_CONTRACT_H */
