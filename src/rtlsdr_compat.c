#include "rtl-sdr.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "librtlsdr_driverkit/driver_contract.h"
#include "librtlsdr_driverkit/rtlsdr_driver.h"

#define RTLSDRDK_COMPAT_NAME "RTL2832U DriverKit"
#define RTLSDRDK_COMPAT_MANUFACTURER "Realtek"
#define RTLSDRDK_COMPAT_PRODUCT "RTL2832U"
#define RTLSDRDK_COMPAT_SERIAL "00000001"

typedef struct rtlsdr_dev {
  rtlsdrdk_device_t* core;
  rtlsdrdk_transport_t transport;

  bool opened;
  bool async_canceled;
  bool rx_running;

  uint32_t rtl_xtal_hz;
  uint32_t tuner_xtal_hz;
  uint32_t center_freq_hz;
  uint32_t sample_rate_hz;

  int freq_correction_ppm;
  int tuner_gain_mode;
  int tuner_gain_tenth_db;
  int tuner_bandwidth_hz;
  int tuner_if_gain_tenth_db[8];
  enum rtlsdr_tuner tuner_type;

  int test_mode;
  int agc_mode;
  int direct_sampling;
  int offset_tuning;

  int bias_tee;
  int bias_tee_gpio_state[32];

  uint8_t eeprom[256];
  uint8_t sample_counter;
} rtlsdr_dev_t;

static const int kR820TGains[] = {
    0, 9, 14, 27, 37, 77, 87, 125, 144, 157,
    166, 197, 207, 229, 254, 280, 297, 328, 338, 364,
    372, 386, 402, 421, 434, 439, 445, 480, 496};

static int compat_control_transfer(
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

  if (direction_in && data != NULL && length > 0u) {
    memset(data, 0, length);
  }
  return (int)length;
}

static int compat_tuner_set_center_freq(void* ctx, uint32_t freq_hz) {
  rtlsdr_dev_t* dev = (rtlsdr_dev_t*)ctx;
  if (dev == NULL) {
    return -1;
  }
  dev->center_freq_hz = freq_hz;
  return 0;
}

static int compat_tuner_set_gain_mode(void* ctx, int manual_mode) {
  rtlsdr_dev_t* dev = (rtlsdr_dev_t*)ctx;
  if (dev == NULL) {
    return -1;
  }
  dev->tuner_gain_mode = manual_mode;
  return 0;
}

static int compat_tuner_set_gain(void* ctx, int gain_tenth_db) {
  rtlsdr_dev_t* dev = (rtlsdr_dev_t*)ctx;
  if (dev == NULL) {
    return -1;
  }
  dev->tuner_gain_tenth_db = gain_tenth_db;
  return 0;
}

static int require_dev(rtlsdr_dev_t* dev) {
  if (dev == NULL) {
    return -1;
  }
  if (!dev->opened || dev->core == NULL) {
    return -1;
  }
  return 0;
}

static void fill_iq_block(rtlsdr_dev_t* dev, unsigned char* dst, uint32_t len) {
  uint32_t i = 0u;
  if (dst == NULL) {
    return;
  }

  for (i = 0u; i < len; ++i) {
    if (dev->test_mode) {
      dst[i] = dev->sample_counter++;
    } else {
      dst[i] = (uint8_t)(128u + ((dev->sample_counter++) & 0x1fu));
    }
  }
}

static int ensure_rx_running(rtlsdr_dev_t* dev) {
  if (!dev->rx_running) {
    if (rtlsdrdk_start_rx(dev->core) != RTLSDRDK_STATUS_OK) {
      return -1;
    }
    dev->rx_running = true;
  }
  return 0;
}

uint32_t rtlsdr_get_device_count(void) {
  return 1u;
}

const char* rtlsdr_get_device_name(uint32_t index) {
  if (index != 0u) {
    return "";
  }
  return RTLSDRDK_COMPAT_NAME;
}

int rtlsdr_get_device_usb_strings(
    uint32_t index,
    char* manufact,
    char* product,
    char* serial) {
  if (index != 0u) {
    return -1;
  }

  if (manufact != NULL) {
    strcpy(manufact, RTLSDRDK_COMPAT_MANUFACTURER);
  }
  if (product != NULL) {
    strcpy(product, RTLSDRDK_COMPAT_PRODUCT);
  }
  if (serial != NULL) {
    strcpy(serial, RTLSDRDK_COMPAT_SERIAL);
  }
  return 0;
}

int rtlsdr_get_index_by_serial(const char* serial) {
  if (serial == NULL) {
    return -1;
  }
  if (strcmp(serial, RTLSDRDK_COMPAT_SERIAL) == 0) {
    return 0;
  }
  return -3;
}

int rtlsdr_open(rtlsdr_dev_t** dev, uint32_t index) {
  rtlsdr_dev_t* out = NULL;

  if (dev == NULL) {
    return -1;
  }
  *dev = NULL;

  if (index != 0u) {
    return -1;
  }

  out = (rtlsdr_dev_t*)calloc(1u, sizeof(*out));
  if (out == NULL) {
    return -1;
  }

  out->rtl_xtal_hz = RTLSDRDK_DEF_RTL_XTAL_FREQ;
  out->tuner_xtal_hz = RTLSDRDK_DEF_RTL_XTAL_FREQ;
  out->sample_rate_hz = 2048000u;
  out->tuner_type = RTLSDR_TUNER_R820T;

  out->transport.ctx = out;
  out->transport.control_transfer = compat_control_transfer;
  out->transport.tuner_set_center_freq = compat_tuner_set_center_freq;
  out->transport.tuner_set_gain_mode = compat_tuner_set_gain_mode;
  out->transport.tuner_set_gain = compat_tuner_set_gain;

  if (rtlsdrdk_device_create(&out->core, &out->transport, 0u) != RTLSDRDK_STATUS_OK) {
    free(out);
    return -1;
  }
  if (rtlsdrdk_open(out->core) != RTLSDRDK_STATUS_OK) {
    rtlsdrdk_device_destroy(out->core);
    free(out);
    return -1;
  }

  out->opened = true;
  out->rx_running = false;
  *dev = out;
  return 0;
}

int rtlsdr_close(rtlsdr_dev_t* dev) {
  if (dev == NULL) {
    return -1;
  }

  if (dev->core != NULL) {
    if (dev->rx_running) {
      (void)rtlsdrdk_stop_rx(dev->core);
    }
    (void)rtlsdrdk_close(dev->core);
    rtlsdrdk_device_destroy(dev->core);
    dev->core = NULL;
  }

  dev->opened = false;
  free(dev);
  return 0;
}

int rtlsdr_set_xtal_freq(
    rtlsdr_dev_t* dev,
    uint32_t rtl_freq,
    uint32_t tuner_freq) {
  if (require_dev(dev) < 0) {
    return -1;
  }

  if (rtl_freq != 0u) {
    dev->rtl_xtal_hz = rtl_freq;
  }
  if (tuner_freq != 0u) {
    dev->tuner_xtal_hz = tuner_freq;
  }
  return 0;
}

int rtlsdr_get_xtal_freq(
    rtlsdr_dev_t* dev,
    uint32_t* rtl_freq,
    uint32_t* tuner_freq) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  if (rtl_freq != NULL) {
    *rtl_freq = dev->rtl_xtal_hz;
  }
  if (tuner_freq != NULL) {
    *tuner_freq = dev->tuner_xtal_hz;
  }
  return 0;
}

int rtlsdr_get_usb_strings(
    rtlsdr_dev_t* dev,
    char* manufact,
    char* product,
    char* serial) {
  (void)dev;
  return rtlsdr_get_device_usb_strings(0u, manufact, product, serial);
}

int rtlsdr_write_eeprom(
    rtlsdr_dev_t* dev,
    uint8_t* data,
    uint8_t offset,
    uint16_t len) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  if (len == 0u) {
    return 0;
  }
  if (data == NULL) {
    return -1;
  }
  if ((uint32_t)offset + (uint32_t)len > sizeof(dev->eeprom)) {
    return -2;
  }

  memcpy(&dev->eeprom[offset], data, len);
  return 0;
}

int rtlsdr_read_eeprom(
    rtlsdr_dev_t* dev,
    uint8_t* data,
    uint8_t offset,
    uint16_t len) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  if (len == 0u) {
    return 0;
  }
  if (data == NULL) {
    return -1;
  }
  if ((uint32_t)offset + (uint32_t)len > sizeof(dev->eeprom)) {
    return -2;
  }

  memcpy(data, &dev->eeprom[offset], len);
  return 0;
}

int rtlsdr_set_center_freq(rtlsdr_dev_t* dev, uint32_t freq) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  if (rtlsdrdk_set_center_freq(dev->core, freq) != RTLSDRDK_STATUS_OK) {
    return -1;
  }
  dev->center_freq_hz = rtlsdrdk_get_center_freq(dev->core);
  return 0;
}

uint32_t rtlsdr_get_center_freq(rtlsdr_dev_t* dev) {
  if (require_dev(dev) < 0) {
    return 0u;
  }
  return rtlsdrdk_get_center_freq(dev->core);
}

int rtlsdr_set_freq_correction(rtlsdr_dev_t* dev, int ppm) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  dev->freq_correction_ppm = ppm;
  return 0;
}

int rtlsdr_get_freq_correction(rtlsdr_dev_t* dev) {
  if (require_dev(dev) < 0) {
    return 0;
  }
  return dev->freq_correction_ppm;
}

enum rtlsdr_tuner rtlsdr_get_tuner_type(rtlsdr_dev_t* dev) {
  if (require_dev(dev) < 0) {
    return RTLSDR_TUNER_UNKNOWN;
  }
  return dev->tuner_type;
}

int rtlsdr_get_tuner_gains(rtlsdr_dev_t* dev, int* gains) {
  int i = 0;
  if (require_dev(dev) < 0) {
    return -1;
  }

  if (gains == NULL) {
    return (int)(sizeof(kR820TGains) / sizeof(kR820TGains[0]));
  }

  for (i = 0; i < (int)(sizeof(kR820TGains) / sizeof(kR820TGains[0])); ++i) {
    gains[i] = kR820TGains[i];
  }
  return (int)(sizeof(kR820TGains) / sizeof(kR820TGains[0]));
}

int rtlsdr_set_tuner_gain(rtlsdr_dev_t* dev, int gain) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  if (rtlsdrdk_set_tuner_gain(dev->core, gain) != RTLSDRDK_STATUS_OK) {
    return -1;
  }
  dev->tuner_gain_tenth_db = rtlsdrdk_get_tuner_gain(dev->core);
  return 0;
}

int rtlsdr_set_tuner_bandwidth(rtlsdr_dev_t* dev, uint32_t bw) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  dev->tuner_bandwidth_hz = (int)bw;
  return 0;
}

int rtlsdr_get_tuner_gain(rtlsdr_dev_t* dev) {
  if (require_dev(dev) < 0) {
    return 0;
  }
  return rtlsdrdk_get_tuner_gain(dev->core);
}

int rtlsdr_set_tuner_if_gain(rtlsdr_dev_t* dev, int stage, int gain) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  if (stage < 0 || stage >= (int)(sizeof(dev->tuner_if_gain_tenth_db) / sizeof(dev->tuner_if_gain_tenth_db[0]))) {
    return -1;
  }
  dev->tuner_if_gain_tenth_db[stage] = gain;
  return 0;
}

int rtlsdr_set_tuner_gain_mode(rtlsdr_dev_t* dev, int manual) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  if (rtlsdrdk_set_tuner_gain_mode(dev->core, manual) != RTLSDRDK_STATUS_OK) {
    return -1;
  }
  dev->tuner_gain_mode = rtlsdrdk_get_tuner_gain_mode(dev->core);
  return 0;
}

int rtlsdr_set_sample_rate(rtlsdr_dev_t* dev, uint32_t rate) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  if (rtlsdrdk_set_sample_rate(dev->core, rate) != RTLSDRDK_STATUS_OK) {
    return -1;
  }
  dev->sample_rate_hz = rtlsdrdk_get_sample_rate(dev->core);
  return 0;
}

uint32_t rtlsdr_get_sample_rate(rtlsdr_dev_t* dev) {
  if (require_dev(dev) < 0) {
    return 0u;
  }
  return rtlsdrdk_get_sample_rate(dev->core);
}

int rtlsdr_set_testmode(rtlsdr_dev_t* dev, int on) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  dev->test_mode = (on != 0);
  return 0;
}

int rtlsdr_set_agc_mode(rtlsdr_dev_t* dev, int on) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  dev->agc_mode = (on != 0);
  return 0;
}

int rtlsdr_set_direct_sampling(rtlsdr_dev_t* dev, int on) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  if (on < 0 || on > 2) {
    return -1;
  }
  dev->direct_sampling = on;
  return 0;
}

int rtlsdr_get_direct_sampling(rtlsdr_dev_t* dev) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  return dev->direct_sampling;
}

int rtlsdr_set_offset_tuning(rtlsdr_dev_t* dev, int on) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  dev->offset_tuning = (on != 0);
  return 0;
}

int rtlsdr_get_offset_tuning(rtlsdr_dev_t* dev) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  return dev->offset_tuning;
}

int rtlsdr_reset_buffer(rtlsdr_dev_t* dev) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  dev->sample_counter = 0u;
  return (rtlsdrdk_reset_buffer(dev->core) == RTLSDRDK_STATUS_OK) ? 0 : -1;
}

int rtlsdr_read_sync(rtlsdr_dev_t* dev, void* buf, int len, int* n_read) {
  unsigned char* out = (unsigned char*)buf;
  size_t written = 0u;
  size_t read = 0u;
  if (require_dev(dev) < 0 || buf == NULL || len < 0 || n_read == NULL) {
    return -1;
  }
  if (ensure_rx_running(dev) < 0) {
    return -1;
  }

  fill_iq_block(dev, out, (uint32_t)len);
  written = rtlsdrdk_write_rx_samples(dev->core, out, (size_t)len);
  read = rtlsdrdk_read_rx_samples(dev->core, out, (size_t)len);
  *n_read = (int)(read < written ? read : written);
  return 0;
}

int rtlsdr_wait_async(rtlsdr_dev_t* dev, rtlsdr_read_async_cb_t cb, void* ctx) {
  return rtlsdr_read_async(dev, cb, ctx, 0u, 0u);
}

int rtlsdr_read_async(
    rtlsdr_dev_t* dev,
    rtlsdr_read_async_cb_t cb,
    void* ctx,
    uint32_t buf_num,
    uint32_t buf_len) {
  unsigned char* block = NULL;
  unsigned char* read_block = NULL;
  uint32_t i = 0u;

  if (require_dev(dev) < 0 || cb == NULL) {
    return -1;
  }

  if (buf_num == 0u) {
    buf_num = RTLSDRDK_TRANSFER_COUNT;
  }
  if (buf_len == 0u) {
    buf_len = RTLSDRDK_TRANSFER_BUFFER_SIZE;
  }
  if ((buf_len % 512u) != 0u) {
    return -1;
  }

  block = (unsigned char*)malloc(buf_len);
  read_block = (unsigned char*)malloc(buf_len);
  if (block == NULL || read_block == NULL) {
    free(block);
    free(read_block);
    return -1;
  }
  if (ensure_rx_running(dev) < 0) {
    free(block);
    free(read_block);
    return -1;
  }

  dev->async_canceled = false;
  for (i = 0u; i < buf_num; ++i) {
    size_t written = 0u;
    size_t read = 0u;
    if (dev->async_canceled) {
      break;
    }
    fill_iq_block(dev, block, buf_len);
    written = rtlsdrdk_write_rx_samples(dev->core, block, (size_t)buf_len);
    read = rtlsdrdk_read_rx_samples(dev->core, read_block, (size_t)buf_len);
    if (read > written) {
      read = written;
    }
    cb(read_block, (uint32_t)read, ctx);
  }

  free(block);
  free(read_block);
  return 0;
}

int rtlsdr_cancel_async(rtlsdr_dev_t* dev) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  dev->async_canceled = true;
  return 0;
}

int rtlsdr_set_bias_tee(rtlsdr_dev_t* dev, int on) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  dev->bias_tee = (on != 0);
  return 0;
}

int rtlsdr_set_bias_tee_gpio(rtlsdr_dev_t* dev, int gpio, int on) {
  if (require_dev(dev) < 0) {
    return -1;
  }
  if (gpio < 0 || gpio >= (int)(sizeof(dev->bias_tee_gpio_state) / sizeof(dev->bias_tee_gpio_state[0]))) {
    return -1;
  }
  dev->bias_tee_gpio_state[gpio] = (on != 0);
  return 0;
}
