#include "hackrf.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libhackrf_driverkit/driver_contract.h"
#include "libhackrf_driverkit/hackrf_driver.h"
#include "libhackrf_driverkit/ring_buffer.h"

#define HACKRF_COMPAT_VERSION "libhackrf-driverkit 0.1.0"
#define HACKRF_COMPAT_RELEASE "driverkit-compat"
#define HACKRF_COMPAT_FW_VERSION "driverkit-compat-fw"
#define HACKRF_COMPAT_SERIAL "0000000000000000driverkit0001"
#define HACKRF_COMPAT_SPIFLASH_SIZE (1024u * 1024u)

static const uint32_t kFilterBandwidthTable[] = {
    1750000u,
    2500000u,
    3500000u,
    5000000u,
    5500000u,
    6000000u,
    7000000u,
    8000000u,
    9000000u,
    10000000u,
    12000000u,
    14000000u,
    15000000u,
    20000000u,
    24000000u,
    28000000u,
    0u,
};

#if defined(__APPLE__)
#define HACKRFDK_WEAK_IMPORT __attribute__((weak_import))
#elif defined(__GNUC__) || defined(__clang__)
#define HACKRFDK_WEAK_IMPORT __attribute__((weak))
#else
#define HACKRFDK_WEAK_IMPORT
#endif

struct hackrf_device {
  hackrfdk_device_t* core;
  hackrfdk_transport_t transport;

  hackrf_sample_block_cb_fn rx_callback;
  hackrf_sample_block_cb_fn tx_callback;
  hackrf_tx_block_complete_cb_fn tx_block_complete_callback;
  hackrf_flush_cb_fn tx_flush_callback;

  void* rx_ctx;
  void* tx_ctx;
  void* tx_flush_ctx;

  bool rx_running;
  bool tx_running;
  bool sweep_initialized;
  bool tx_flush_pending;
  uint32_t sweep_num_bytes;
  uint32_t sweep_step_width;
  uint32_t sweep_offset;
  enum sweep_style sweep_style;
  uint16_t sweep_ranges[2 * MAX_SWEEP_RANGES];
  int sweep_num_ranges;

  uint32_t baseband_filter_bandwidth_hz;
  uint32_t tx_underrun_limit;
  uint32_t rx_overrun_limit;

  uint64_t explicit_if_hz;
  uint64_t explicit_lo_hz;
  enum rf_path_filter explicit_path;

  uint8_t hw_sync_mode;
  uint8_t clkout_enabled;
  uint8_t ui_enabled;
  uint8_t led_state;
  uint8_t narrowband_filter;
  uint8_t fpga_bitstream;
  uint8_t amp_enabled;
  uint8_t antenna_enabled;
  uint8_t rx_test_counter;

  uint16_t max2837_regs[256];
  uint16_t max2831_regs[256];
  uint16_t rffc5071_regs[256];
  uint16_t si5351c_regs[65536];
  uint8_t fpga_regs[256];
  uint64_t radio_regs[16][256];
  uint8_t* spiflash_data;
  uint32_t spiflash_crc;
  uint8_t cpld_bitstream[4096];
  uint32_t cpld_length;

  enum p1_ctrl_signal p1_signal;
  enum p2_ctrl_signal p2_signal;
  enum clkin_ctrl_signal clkin_signal;

  enum operacake_switching_mode operacake_modes[HACKRF_OPERACAKE_MAX_BOARDS];
  uint8_t operacake_port_a[HACKRF_OPERACAKE_MAX_BOARDS];
  uint8_t operacake_port_b[HACKRF_OPERACAKE_MAX_BOARDS];
  hackrf_operacake_dwell_time operacake_dwell[HACKRF_OPERACAKE_MAX_DWELL_TIMES];
  uint8_t operacake_dwell_count;
  hackrf_operacake_freq_range operacake_freq[HACKRF_OPERACAKE_MAX_FREQ_RANGES];
  uint8_t operacake_freq_count;

  hackrf_bias_t_user_settting_req bias_opts;
};

static bool g_initialized = false;
static uint32_t g_open_devices = 0u;

/*
 * Optional bridge hooks for wiring this compatibility layer to a real
 * transport implementation without changing upstream libhackrf symbols.
 */
extern int hackrfdk_compat_transport_open(
    hackrf_device* device,
    hackrfdk_transport_t* out_transport) HACKRFDK_WEAK_IMPORT;
extern void hackrfdk_compat_transport_close(
    hackrf_device* device,
    const hackrfdk_transport_t* transport) HACKRFDK_WEAK_IMPORT;

static int hackrfdk_to_hackrf_status(int status) {
  switch (status) {
    case HACKRFDK_STATUS_OK:
      return HACKRF_SUCCESS;
    case HACKRFDK_STATUS_BAD_ARG:
      return HACKRF_ERROR_INVALID_PARAM;
    case HACKRFDK_STATUS_STATE:
      return HACKRF_ERROR_BUSY;
    case HACKRFDK_STATUS_NOMEM:
      return HACKRF_ERROR_NO_MEM;
    case HACKRFDK_STATUS_IO:
    default:
      return HACKRF_ERROR_LIBUSB;
  }
}

static int require_device(const hackrf_device* device) {
  if (device == NULL) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  return HACKRF_SUCCESS;
}

static int require_initialized(void) {
  if (!g_initialized) {
    return HACKRF_ERROR_LIBUSB;
  }
  return HACKRF_SUCCESS;
}

static char* compat_strdup(const char* src) {
  size_t len = 0u;
  char* out = NULL;

  if (src == NULL) {
    return NULL;
  }

  len = strlen(src) + 1u;
  out = (char*)malloc(len);
  if (out == NULL) {
    return NULL;
  }
  memcpy(out, src, len);
  return out;
}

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
    ((uint8_t*)data)[0] = 1u;
  }

  return (int)length;
}

static int configure_transport(hackrf_device* device) {
  int status = HACKRF_SUCCESS;

  if (device == NULL) {
    return HACKRF_ERROR_INVALID_PARAM;
  }

  memset(&device->transport, 0, sizeof(device->transport));

  if (hackrfdk_compat_transport_open != NULL) {
    status = hackrfdk_compat_transport_open(device, &device->transport);
    if (status != HACKRF_SUCCESS) {
      return status;
    }
    if (device->transport.control_transfer == NULL) {
      return HACKRF_ERROR_OTHER;
    }
    return HACKRF_SUCCESS;
  }

  device->transport.ctx = device;
  device->transport.control_transfer = compat_control_transfer;
  return HACKRF_SUCCESS;
}

static void release_transport(hackrf_device* device) {
  if (device == NULL) {
    return;
  }

  if (hackrfdk_compat_transport_close != NULL) {
    hackrfdk_compat_transport_close(device, &device->transport);
  }

  device->transport.ctx = NULL;
  device->transport.control_transfer = NULL;
}

static int check_open_target(hackrf_device* device) {
  int status = require_device(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if (device->core == NULL) {
    return HACKRF_ERROR_OTHER;
  }
  return HACKRF_SUCCESS;
}

static uint64_t compute_explicit_center(
    uint64_t if_freq_hz,
    uint64_t lo_freq_hz,
    enum rf_path_filter path,
    bool* ok) {
  *ok = true;
  switch (path) {
    case RF_PATH_FILTER_BYPASS:
      return if_freq_hz;
    case RF_PATH_FILTER_LOW_PASS:
      if (if_freq_hz < lo_freq_hz) {
        *ok = false;
        return 0u;
      }
      return if_freq_hz - lo_freq_hz;
    case RF_PATH_FILTER_HIGH_PASS:
      if (UINT64_MAX - if_freq_hz < lo_freq_hz) {
        *ok = false;
        return 0u;
      }
      return if_freq_hz + lo_freq_hz;
    default:
      *ok = false;
      return 0u;
  }
}

static uint32_t crc32_update(uint32_t crc, const uint8_t* data, size_t len) {
  size_t i = 0u;
  uint32_t c = crc ^ 0xFFFFFFFFu;

  for (i = 0u; i < len; ++i) {
    uint32_t b = (uint32_t)data[i];
    uint32_t j = 0u;
    c ^= b;
    for (j = 0u; j < 8u; ++j) {
      if ((c & 1u) != 0u) {
        c = (c >> 1u) ^ 0xEDB88320u;
      } else {
        c >>= 1u;
      }
    }
  }

  return c ^ 0xFFFFFFFFu;
}

static void fill_rx_samples(uint8_t* dst, size_t len, uint8_t* counter) {
  size_t i = 0u;
  uint8_t c = *counter;

  for (i = 0u; i < len; ++i) {
    dst[i] = (uint8_t)(c + (uint8_t)(i & 0x3Fu));
  }

  *counter = (uint8_t)(c + (uint8_t)(len & 0xFFu));
}

static void emit_rx_callback_blocks(hackrf_device* device, bool sweep_mode) {
  size_t block = 0u;
  uint8_t transfer_buffer[HACKRFDK_TRANSFER_BUFFER_SIZE] = {0};
  hackrf_transfer transfer = {0};

  if (device == NULL || device->rx_callback == NULL) {
    return;
  }

  transfer.device = device;
  transfer.buffer = transfer_buffer;
  transfer.buffer_length = (int)sizeof(transfer_buffer);
  transfer.valid_length = transfer.buffer_length;
  transfer.rx_ctx = device->rx_ctx;
  transfer.tx_ctx = NULL;

  for (block = 0u; block < HACKRFDK_TRANSFER_COUNT; ++block) {
    int callback_status = 0;
    size_t produced = sizeof(transfer_buffer);

    if (!device->rx_running) {
      break;
    }

    if (sweep_mode && device->sweep_num_ranges > 0) {
      uint64_t hz = (uint64_t)device->sweep_ranges[(int)(2u * (block % (size_t)device->sweep_num_ranges))] * 1000000ULL;
      transfer_buffer[0] = (uint8_t)(hz & 0xFFu);
      transfer_buffer[1] = (uint8_t)((hz >> 8u) & 0xFFu);
      transfer_buffer[2] = (uint8_t)((hz >> 16u) & 0xFFu);
      transfer_buffer[3] = (uint8_t)((hz >> 24u) & 0xFFu);
      transfer_buffer[4] = (uint8_t)((hz >> 32u) & 0xFFu);
      transfer_buffer[5] = (uint8_t)((hz >> 40u) & 0xFFu);
      transfer_buffer[6] = (uint8_t)((hz >> 48u) & 0xFFu);
      transfer_buffer[7] = (uint8_t)((hz >> 56u) & 0xFFu);
      transfer_buffer[8] = 0u;
      transfer_buffer[9] = 0u;
      fill_rx_samples(transfer_buffer + 10, sizeof(transfer_buffer) - 10u, &device->rx_test_counter);
    } else {
      fill_rx_samples(transfer_buffer, sizeof(transfer_buffer), &device->rx_test_counter);
    }

    if (device->rx_overrun_limit > 0u && produced > device->rx_overrun_limit) {
      produced = device->rx_overrun_limit;
    }

    transfer.valid_length = (int)produced;
    (void)hackrfdk_write_rx_samples(device->core, transfer_buffer, produced);

    callback_status = device->rx_callback(&transfer);
    if (callback_status != 0) {
      (void)hackrfdk_stop_rx(device->core);
      device->rx_running = false;
      break;
    }
  }
}

static void consume_tx_callback_blocks(hackrf_device* device) {
  size_t block = 0u;
  uint8_t transfer_buffer[HACKRFDK_TRANSFER_BUFFER_SIZE] = {0};
  uint8_t drain_buffer[HACKRFDK_TRANSFER_BUFFER_SIZE] = {0};
  hackrf_transfer transfer = {0};

  if (device == NULL || device->tx_callback == NULL) {
    return;
  }

  transfer.device = device;
  transfer.buffer = transfer_buffer;
  transfer.buffer_length = (int)sizeof(transfer_buffer);
  transfer.valid_length = transfer.buffer_length;
  transfer.rx_ctx = NULL;
  transfer.tx_ctx = device->tx_ctx;

  for (block = 0u; block < HACKRFDK_TRANSFER_COUNT; ++block) {
    int callback_status = 0;
    size_t valid = 0u;

    if (!device->tx_running) {
      break;
    }

    memset(transfer_buffer, 0, sizeof(transfer_buffer));
    transfer.valid_length = transfer.buffer_length;
    callback_status = device->tx_callback(&transfer);

    if (transfer.valid_length < 0) {
      valid = 0u;
    } else if ((size_t)transfer.valid_length > sizeof(transfer_buffer)) {
      valid = sizeof(transfer_buffer);
    } else {
      valid = (size_t)transfer.valid_length;
    }

    if (device->tx_underrun_limit > 0u && valid < device->tx_underrun_limit) {
      device->tx_flush_pending = true;
    }

    if (valid > 0u) {
      (void)hackrfdk_write_tx_samples(device->core, transfer_buffer, valid);
      (void)hackrfdk_read_tx_samples(device->core, drain_buffer, valid);
    } else {
      hackrfdk_ring_record_underrun((void*)hackrfdk_get_tx_ring_memory(device->core));
    }

    if (device->tx_block_complete_callback != NULL) {
      device->tx_block_complete_callback(&transfer, callback_status == 0 ? 1 : 0);
    }

    if (callback_status != 0) {
      device->tx_flush_pending = true;
      break;
    }
  }
}

int ADDCALL hackrf_init() {
  g_initialized = true;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_exit() {
  if (g_open_devices != 0u) {
    return HACKRF_ERROR_NOT_LAST_DEVICE;
  }
  g_initialized = false;
  return HACKRF_SUCCESS;
}

const char* ADDCALL hackrf_library_version() {
  return HACKRF_COMPAT_VERSION;
}

const char* ADDCALL hackrf_library_release() {
  return HACKRF_COMPAT_RELEASE;
}

hackrf_device_list_t* ADDCALL hackrf_device_list() {
  hackrf_device_list_t* list = NULL;

  if (require_initialized() != HACKRF_SUCCESS) {
    return NULL;
  }

  list = (hackrf_device_list_t*)calloc(1u, sizeof(*list));
  if (list == NULL) {
    return NULL;
  }

  list->devicecount = 1;
  list->serial_numbers = (char**)calloc(1u, sizeof(char*));
  list->usb_board_ids = (enum hackrf_usb_board_id*)calloc(1u, sizeof(enum hackrf_usb_board_id));
  list->usb_device_index = (int*)calloc(1u, sizeof(int));
  if (list->serial_numbers == NULL || list->usb_board_ids == NULL || list->usb_device_index == NULL) {
    hackrf_device_list_free(list);
    return NULL;
  }

  list->serial_numbers[0] = compat_strdup(HACKRF_COMPAT_SERIAL);
  if (list->serial_numbers[0] == NULL) {
    hackrf_device_list_free(list);
    return NULL;
  }

  list->usb_board_ids[0] = USB_BOARD_ID_HACKRF_ONE;
  list->usb_device_index[0] = 0;
  list->usb_devicecount = 0;
  list->usb_devices = NULL;
  return list;
}

int ADDCALL hackrf_device_list_open(
    hackrf_device_list_t* list,
    int idx,
    hackrf_device** device) {
  if (list == NULL || device == NULL) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if (idx < 0 || idx >= list->devicecount) {
    return HACKRF_ERROR_NOT_FOUND;
  }
  return hackrf_open(device);
}

int ADDCALL hackrf_device_list_bus_sharing(
    hackrf_device_list_t* list,
    int idx) {
  if (list == NULL) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if (idx < 0 || idx >= list->devicecount) {
    return HACKRF_ERROR_NOT_FOUND;
  }
  return 0;
}

void ADDCALL hackrf_device_list_free(hackrf_device_list_t* list) {
  if (list == NULL) {
    return;
  }

  if (list->serial_numbers != NULL) {
    int i = 0;
    for (i = 0; i < list->devicecount; ++i) {
      free(list->serial_numbers[i]);
    }
  }

  free(list->serial_numbers);
  free(list->usb_board_ids);
  free(list->usb_device_index);
  free(list->usb_devices);
  free(list);
}

int ADDCALL hackrf_open(hackrf_device** device) {
  hackrf_device* out = NULL;
  int status = HACKRF_SUCCESS;

  if (device == NULL) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  *device = NULL;

  status = require_initialized();
  if (status != HACKRF_SUCCESS) {
    return status;
  }

  out = (hackrf_device*)calloc(1u, sizeof(*out));
  if (out == NULL) {
    return HACKRF_ERROR_NO_MEM;
  }

  status = configure_transport(out);
  if (status != HACKRF_SUCCESS) {
    free(out);
    return status;
  }

  out->explicit_path = RF_PATH_FILTER_BYPASS;
  out->p1_signal = P1_SIGNAL_TRIGGER_IN;
  out->p2_signal = P2_SIGNAL_CLK3;
  out->clkin_signal = CLKIN_SIGNAL_P1;
  out->spiflash_data = (uint8_t*)malloc(HACKRF_COMPAT_SPIFLASH_SIZE);
  if (out->spiflash_data == NULL) {
    release_transport(out);
    free(out);
    return HACKRF_ERROR_NO_MEM;
  }
  memset(out->spiflash_data, 0xFF, HACKRF_COMPAT_SPIFLASH_SIZE);
  out->spiflash_crc = crc32_update(0u, out->spiflash_data, HACKRF_COMPAT_SPIFLASH_SIZE);

  status = hackrfdk_to_hackrf_status(
      hackrfdk_device_create(&out->core, &out->transport, 0u, 0u));
  if (status != HACKRF_SUCCESS) {
    release_transport(out);
    free(out->spiflash_data);
    free(out);
    return status;
  }

  status = hackrfdk_to_hackrf_status(hackrfdk_open(out->core));
  if (status != HACKRF_SUCCESS) {
    hackrfdk_device_destroy(out->core);
    release_transport(out);
    free(out->spiflash_data);
    free(out);
    return status;
  }

  *device = out;
  g_open_devices += 1u;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_open_by_serial(
    const char* const desired_serial_number,
    hackrf_device** device) {
  if (desired_serial_number != NULL &&
      strcmp(desired_serial_number, HACKRF_COMPAT_SERIAL) != 0) {
    return HACKRF_ERROR_NOT_FOUND;
  }
  return hackrf_open(device);
}

int ADDCALL hackrf_close(hackrf_device* device) {
  int status = require_device(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }

  device->rx_running = false;
  device->tx_running = false;

  status = hackrfdk_to_hackrf_status(hackrfdk_close(device->core));
  hackrfdk_device_destroy(device->core);
  release_transport(device);
  free(device->spiflash_data);
  free(device);

  if (g_open_devices > 0u) {
    g_open_devices -= 1u;
  }
  return status;
}

int ADDCALL hackrf_start_rx(
    hackrf_device* device,
    hackrf_sample_block_cb_fn callback,
    void* rx_ctx) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || callback == NULL) {
    return (callback == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }

  status = hackrfdk_to_hackrf_status(hackrfdk_start_rx(device->core));
  if (status != HACKRF_SUCCESS) {
    return status;
  }

  device->rx_callback = callback;
  device->rx_ctx = rx_ctx;
  device->rx_running = true;
  emit_rx_callback_blocks(device, false);
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_stop_rx(hackrf_device* device) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }

  status = hackrfdk_to_hackrf_status(hackrfdk_stop_rx(device->core));
  if (status != HACKRF_SUCCESS) {
    return status;
  }

  device->rx_running = false;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_start_tx(
    hackrf_device* device,
    hackrf_sample_block_cb_fn callback,
    void* tx_ctx) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || callback == NULL) {
    return (callback == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }

  status = hackrfdk_to_hackrf_status(hackrfdk_start_tx(device->core));
  if (status != HACKRF_SUCCESS) {
    return status;
  }

  device->tx_callback = callback;
  device->tx_ctx = tx_ctx;
  device->tx_running = true;
  device->tx_flush_pending = false;
  consume_tx_callback_blocks(device);
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_tx_block_complete_callback(
    hackrf_device* device,
    hackrf_tx_block_complete_cb_fn callback) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->tx_block_complete_callback = callback;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_enable_tx_flush(
    hackrf_device* device,
    hackrf_flush_cb_fn callback,
    void* flush_ctx) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->tx_flush_callback = callback;
  device->tx_flush_ctx = flush_ctx;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_stop_tx(hackrf_device* device) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }

  status = hackrfdk_to_hackrf_status(hackrfdk_stop_tx(device->core));
  if (status != HACKRF_SUCCESS) {
    return status;
  }

  device->tx_running = false;
  if (device->tx_flush_callback != NULL && device->tx_flush_pending) {
    device->tx_flush_callback(device->tx_flush_ctx, 1);
  }
  device->tx_flush_pending = false;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_get_m0_state(hackrf_device* device, hackrf_m0_state* value) {
  hackrfdk_stream_stats_t stats = {0};
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || value == NULL) {
    return (value == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }

  memset(value, 0, sizeof(*value));
  value->requested_mode = (uint16_t)(device->tx_running ? 4u : (device->rx_running ? 2u : 0u));
  value->active_mode = (uint32_t)value->requested_mode;
  if (hackrfdk_get_stats(device->core, &stats) == HACKRFDK_STATUS_OK) {
    value->m0_count = (uint32_t)(stats.rx_bytes_written & 0xFFFFFFFFu);
    value->m4_count = (uint32_t)(stats.tx_bytes_read & 0xFFFFFFFFu);
    value->num_shortfalls = (uint32_t)(stats.tx_underrun_events & 0xFFFFFFFFu);
    value->longest_shortfall = 0u;
    value->shortfall_limit = device->tx_underrun_limit;
    value->threshold = device->rx_overrun_limit;
  }
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_read_selftest(hackrf_device* device, hackrf_selftest* value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || value == NULL) {
    return (value == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }

  memset(value, 0, sizeof(*value));
  value->pass = true;
  (void)snprintf(value->msg, sizeof(value->msg), "driverkit compatibility selftest: pass");
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_test_rtc_osc(hackrf_device* device, bool* pass) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || pass == NULL) {
    return (pass == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  *pass = true;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_read_adc(
    hackrf_device* device,
    uint8_t adc_channel,
    uint16_t* value) {
  int status = check_open_target(device);
  (void)adc_channel;
  if (status != HACKRF_SUCCESS || value == NULL) {
    return (value == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  *value = 0u;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_tx_underrun_limit(hackrf_device* device, uint32_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->tx_underrun_limit = value;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_rx_overrun_limit(hackrf_device* device, uint32_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->rx_overrun_limit = value;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_is_streaming(hackrf_device* device) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if (device->rx_running || device->tx_running) {
    return HACKRF_TRUE;
  }
  return HACKRF_ERROR_STREAMING_STOPPED;
}

int ADDCALL hackrf_max2837_read(
    hackrf_device* device,
    uint8_t register_number,
    uint16_t* value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || value == NULL) {
    return (value == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  *value = device->max2837_regs[register_number];
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_max2831_read(
    hackrf_device* device,
    uint8_t register_number,
    uint16_t* value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || value == NULL) {
    return (value == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  *value = device->max2831_regs[register_number];
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_max2837_write(
    hackrf_device* device,
    uint8_t register_number,
    uint16_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->max2837_regs[register_number] = value;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_max2831_write(
    hackrf_device* device,
    uint8_t register_number,
    uint16_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->max2831_regs[register_number] = value;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_si5351c_read(
    hackrf_device* device,
    uint16_t register_number,
    uint16_t* value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || value == NULL) {
    return (value == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  *value = device->si5351c_regs[register_number];
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_si5351c_write(
    hackrf_device* device,
    uint16_t register_number,
    uint16_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->si5351c_regs[register_number] = value;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_baseband_filter_bandwidth(
    hackrf_device* device,
    const uint32_t bandwidth_hz) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->baseband_filter_bandwidth_hz =
      hackrf_compute_baseband_filter_bw(bandwidth_hz);
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_rffc5071_read(
    hackrf_device* device,
    uint8_t register_number,
    uint16_t* value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || value == NULL) {
    return (value == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  *value = device->rffc5071_regs[register_number];
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_rffc5071_write(
    hackrf_device* device,
    uint8_t register_number,
    uint16_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->rffc5071_regs[register_number] = value;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_fpga_read_register(
    hackrf_device* device,
    uint8_t register_number,
    uint8_t* value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || value == NULL) {
    return (value == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  *value = device->fpga_regs[register_number];
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_fpga_write_register(
    hackrf_device* device,
    uint8_t register_number,
    uint8_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->fpga_regs[register_number] = value;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_spiflash_erase(hackrf_device* device) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if (device->spiflash_data == NULL) {
    return HACKRF_ERROR_OTHER;
  }
  memset(device->spiflash_data, 0xFF, HACKRF_COMPAT_SPIFLASH_SIZE);
  device->spiflash_crc = crc32_update(0u, device->spiflash_data, HACKRF_COMPAT_SPIFLASH_SIZE);
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_spiflash_write(
    hackrf_device* device,
    const uint32_t address,
    const uint16_t length,
    unsigned char* const data) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if (data == NULL || length == 0u || length > 256u) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if (address >= HACKRF_COMPAT_SPIFLASH_SIZE ||
      (uint32_t)length > (HACKRF_COMPAT_SPIFLASH_SIZE - address)) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  memcpy(device->spiflash_data + address, data, length);
  device->spiflash_crc = crc32_update(0u, device->spiflash_data, HACKRF_COMPAT_SPIFLASH_SIZE);
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_spiflash_read(
    hackrf_device* device,
    const uint32_t address,
    const uint16_t length,
    unsigned char* data) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if (data == NULL || length == 0u || length > 256u) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if (address >= HACKRF_COMPAT_SPIFLASH_SIZE ||
      (uint32_t)length > (HACKRF_COMPAT_SPIFLASH_SIZE - address)) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  memcpy(data, device->spiflash_data + address, length);
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_spiflash_status(hackrf_device* device, uint8_t* data) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || data == NULL) {
    return (data == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  data[0] = 0x00u;
  data[1] = 0x00u;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_spiflash_clear_status(hackrf_device* device) {
  return check_open_target(device);
}

int ADDCALL hackrf_cpld_write(
    hackrf_device* device,
    unsigned char* const data,
    const unsigned int total_length) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if (data == NULL || total_length == 0u || total_length > sizeof(device->cpld_bitstream)) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  memcpy(device->cpld_bitstream, data, total_length);
  device->cpld_length = total_length;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_board_id_read(hackrf_device* device, uint8_t* value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || value == NULL) {
    return (value == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  *value = (uint8_t)BOARD_ID_HACKRF1_R9;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_version_string_read(
    hackrf_device* device,
    char* version,
    uint8_t length) {
  int status = check_open_target(device);
  size_t max_copy = 0u;

  if (status != HACKRF_SUCCESS || version == NULL) {
    return (version == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }

  max_copy = strlen(HACKRF_COMPAT_FW_VERSION);
  if (max_copy > (size_t)length) {
    max_copy = (size_t)length;
  }
  memcpy(version, HACKRF_COMPAT_FW_VERSION, max_copy);
  version[max_copy] = '\0';
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_usb_api_version_read(hackrf_device* device, uint16_t* version) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || version == NULL) {
    return (version == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  *version = 0x0107u;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_freq(hackrf_device* device, const uint64_t freq_hz) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  return hackrfdk_to_hackrf_status(hackrfdk_set_freq(device->core, freq_hz));
}

int ADDCALL hackrf_set_freq_explicit(
    hackrf_device* device,
    const uint64_t if_freq_hz,
    const uint64_t lo_freq_hz,
    const enum rf_path_filter path) {
  bool ok = false;
  uint64_t center_hz = 0u;
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }

  center_hz = compute_explicit_center(if_freq_hz, lo_freq_hz, path, &ok);
  if (!ok) {
    return HACKRF_ERROR_INVALID_PARAM;
  }

  device->explicit_if_hz = if_freq_hz;
  device->explicit_lo_hz = lo_freq_hz;
  device->explicit_path = path;
  return hackrf_set_freq(device, center_hz);
}

int ADDCALL hackrf_set_sample_rate_manual(
    hackrf_device* device,
    const uint32_t freq_hz,
    const uint32_t divider) {
  int status = check_open_target(device);
  uint32_t effective_hz = 0u;
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  status = hackrfdk_to_hackrf_status(
      hackrfdk_set_sample_rate_manual(device->core, freq_hz, divider));
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  effective_hz = divider == 0u ? freq_hz : (freq_hz / divider);
  device->baseband_filter_bandwidth_hz =
      hackrf_compute_baseband_filter_bw((effective_hz * 3u) / 4u);
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_sample_rate(
    hackrf_device* device,
    const double freq_hz) {
  uint32_t rounded = 0u;
  if (!isfinite(freq_hz) || freq_hz <= 0.0 || freq_hz > (double)UINT32_MAX) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  rounded = (uint32_t)llround(freq_hz);
  return hackrf_set_sample_rate_manual(device, rounded, 1u);
}

int ADDCALL hackrf_set_amp_enable(hackrf_device* device, const uint8_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  status = hackrfdk_to_hackrf_status(hackrfdk_set_amp_enable(device->core, value != 0u));
  if (status == HACKRF_SUCCESS) {
    device->amp_enabled = (uint8_t)(value != 0u);
  }
  return status;
}

int ADDCALL hackrf_board_partid_serialno_read(
    hackrf_device* device,
    read_partid_serialno_t* read_partid_serialno) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || read_partid_serialno == NULL) {
    return (read_partid_serialno == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }

  memset(read_partid_serialno, 0, sizeof(*read_partid_serialno));
  read_partid_serialno->part_id[0] = 0x4320u;
  read_partid_serialno->part_id[1] = 0x0001u;
  read_partid_serialno->serial_no[0] = 0x4452564bu;
  read_partid_serialno->serial_no[1] = 0x49543031u;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_lna_gain(hackrf_device* device, uint32_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  return hackrfdk_to_hackrf_status(hackrfdk_set_lna_gain(device->core, value));
}

int ADDCALL hackrf_set_vga_gain(hackrf_device* device, uint32_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  return hackrfdk_to_hackrf_status(hackrfdk_set_vga_gain(device->core, value));
}

int ADDCALL hackrf_set_txvga_gain(hackrf_device* device, uint32_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  return hackrfdk_to_hackrf_status(hackrfdk_set_txvga_gain(device->core, value));
}

int ADDCALL hackrf_set_antenna_enable(hackrf_device* device, const uint8_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  status = hackrfdk_to_hackrf_status(hackrfdk_set_antenna_enable(device->core, value != 0u));
  if (status == HACKRF_SUCCESS) {
    device->antenna_enabled = (uint8_t)(value != 0u);
  }
  return status;
}

const char* ADDCALL hackrf_error_name(enum hackrf_error errcode) {
  switch (errcode) {
    case HACKRF_SUCCESS:
      return "HACKRF_SUCCESS";
    case HACKRF_TRUE:
      return "HACKRF_TRUE";
    case HACKRF_ERROR_INVALID_PARAM:
      return "invalid parameter(s)";
    case HACKRF_ERROR_NOT_FOUND:
      return "HackRF not found";
    case HACKRF_ERROR_BUSY:
      return "HackRF busy";
    case HACKRF_ERROR_NO_MEM:
      return "insufficient memory";
    case HACKRF_ERROR_LIBUSB:
      return "USB error";
    case HACKRF_ERROR_THREAD:
      return "transfer thread error";
    case HACKRF_ERROR_STREAMING_THREAD_ERR:
      return "streaming thread encountered an error";
    case HACKRF_ERROR_STREAMING_STOPPED:
      return "streaming stopped";
    case HACKRF_ERROR_STREAMING_EXIT_CALLED:
      return "streaming terminated";
    case HACKRF_ERROR_USB_API_VERSION:
      return "feature not supported by installed firmware";
    case HACKRF_ERROR_NOT_LAST_DEVICE:
      return "one or more HackRFs still in use";
    case HACKRF_ERROR_OTHER:
      return "unspecified error";
    default:
      return "unknown error code";
  }
}

const char* ADDCALL hackrf_board_id_name(enum hackrf_board_id board_id) {
  switch (board_id) {
    case BOARD_ID_JELLYBEAN:
      return "Jellybean";
    case BOARD_ID_JAWBREAKER:
      return "Jawbreaker";
    case BOARD_ID_HACKRF1_OG:
    case BOARD_ID_HACKRF1_R9:
      return "HackRF One";
    case BOARD_ID_RAD1O:
      return "rad1o";
    case BOARD_ID_PRALINE:
      return "HackRF Pro";
    case BOARD_ID_UNRECOGNIZED:
      return "unrecognized";
    case BOARD_ID_UNDETECTED:
      return "undetected";
    default:
      return "unknown";
  }
}

uint32_t ADDCALL hackrf_board_id_platform(enum hackrf_board_id board_id) {
  switch (board_id) {
    case BOARD_ID_JAWBREAKER:
      return HACKRF_PLATFORM_JAWBREAKER;
    case BOARD_ID_HACKRF1_OG:
      return HACKRF_PLATFORM_HACKRF1_OG;
    case BOARD_ID_RAD1O:
      return HACKRF_PLATFORM_RAD1O;
    case BOARD_ID_HACKRF1_R9:
      return HACKRF_PLATFORM_HACKRF1_R9;
    case BOARD_ID_PRALINE:
      return HACKRF_PLATFORM_PRALINE;
    default:
      return 0u;
  }
}

const char* ADDCALL hackrf_usb_board_id_name(enum hackrf_usb_board_id usb_board_id) {
  switch (usb_board_id) {
    case USB_BOARD_ID_JAWBREAKER:
      return "Jawbreaker";
    case USB_BOARD_ID_HACKRF_ONE:
      return "HackRF One";
    case USB_BOARD_ID_RAD1O:
      return "rad1o";
    case USB_BOARD_ID_INVALID:
      return "Invalid Board ID";
    default:
      return "Unknown Board ID";
  }
}

const char* ADDCALL hackrf_filter_path_name(const enum rf_path_filter path) {
  switch (path) {
    case RF_PATH_FILTER_BYPASS:
      return "mixer bypass";
    case RF_PATH_FILTER_LOW_PASS:
      return "low pass filter";
    case RF_PATH_FILTER_HIGH_PASS:
      return "high pass filter";
    default:
      return "invalid filter path";
  }
}

uint32_t ADDCALL hackrf_compute_baseband_filter_bw_round_down_lt(
    const uint32_t bandwidth_hz) {
  const uint32_t* p = kFilterBandwidthTable;
  while (*p != 0u) {
    if (*p >= bandwidth_hz) {
      break;
    }
    ++p;
  }
  if (p != kFilterBandwidthTable) {
    --p;
  }
  return *p;
}

uint32_t ADDCALL hackrf_compute_baseband_filter_bw(const uint32_t bandwidth_hz) {
  const uint32_t* p = kFilterBandwidthTable;
  while (*p != 0u) {
    if (*p >= bandwidth_hz) {
      break;
    }
    ++p;
  }
  if (p != kFilterBandwidthTable && *p > bandwidth_hz) {
    --p;
  }
  return *p;
}

int ADDCALL hackrf_set_hw_sync_mode(hackrf_device* device, const uint8_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->hw_sync_mode = value;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_init_sweep(
    hackrf_device* device,
    const uint16_t* frequency_list,
    const int num_ranges,
    const uint32_t num_bytes,
    const uint32_t step_width,
    const uint32_t offset,
    const enum sweep_style style) {
  int status = check_open_target(device);
  int i = 0;
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if (num_ranges < 0 || num_ranges > MAX_SWEEP_RANGES) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if (num_ranges > 0 && frequency_list == NULL) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if (style != LINEAR && style != INTERLEAVED) {
    return HACKRF_ERROR_INVALID_PARAM;
  }

  for (i = 0; i < (2 * num_ranges); ++i) {
    device->sweep_ranges[i] = frequency_list[i];
  }
  device->sweep_initialized = true;
  device->sweep_num_ranges = num_ranges;
  device->sweep_num_bytes = num_bytes;
  device->sweep_step_width = step_width;
  device->sweep_offset = offset;
  device->sweep_style = style;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_get_operacake_boards(hackrf_device* device, uint8_t* boards) {
  int status = check_open_target(device);
  int i = 0;
  if (status != HACKRF_SUCCESS || boards == NULL) {
    return (boards == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }

  for (i = 0; i < HACKRF_OPERACAKE_MAX_BOARDS; ++i) {
    boards[i] = HACKRF_OPERACAKE_ADDRESS_INVALID;
  }
  boards[0] = 0u;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_operacake_mode(
    hackrf_device* device,
    uint8_t address,
    enum operacake_switching_mode mode) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if (address >= HACKRF_OPERACAKE_MAX_BOARDS) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if (mode != OPERACAKE_MODE_MANUAL &&
      mode != OPERACAKE_MODE_FREQUENCY &&
      mode != OPERACAKE_MODE_TIME) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  device->operacake_modes[address] = mode;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_get_operacake_mode(
    hackrf_device* device,
    uint8_t address,
    enum operacake_switching_mode* mode) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || mode == NULL) {
    return (mode == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  if (address >= HACKRF_OPERACAKE_MAX_BOARDS) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  *mode = device->operacake_modes[address];
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_operacake_ports(
    hackrf_device* device,
    uint8_t address,
    uint8_t port_a,
    uint8_t port_b) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if (address >= HACKRF_OPERACAKE_MAX_BOARDS) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if (port_a > OPERACAKE_PB4 || port_b > OPERACAKE_PB4) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if (((port_a <= OPERACAKE_PA4) && (port_b <= OPERACAKE_PA4)) ||
      ((port_a >= OPERACAKE_PB1) && (port_b >= OPERACAKE_PB1))) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  device->operacake_port_a[address] = port_a;
  device->operacake_port_b[address] = port_b;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_operacake_dwell_times(
    hackrf_device* device,
    hackrf_operacake_dwell_time* dwell_times,
    uint8_t count) {
  int status = check_open_target(device);
  uint8_t i = 0u;
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if (count > HACKRF_OPERACAKE_MAX_DWELL_TIMES) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if (count > 0u && dwell_times == NULL) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if (count > 0u) {
    for (i = 0u; i < count; ++i) {
      if (dwell_times[i].port > OPERACAKE_PB4) {
        return HACKRF_ERROR_INVALID_PARAM;
      }
    }
    memcpy(device->operacake_dwell, dwell_times, count * sizeof(*dwell_times));
  }
  device->operacake_dwell_count = count;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_operacake_freq_ranges(
    hackrf_device* device,
    hackrf_operacake_freq_range* freq_ranges,
    uint8_t count) {
  int status = check_open_target(device);
  uint8_t i = 0u;
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if (count > HACKRF_OPERACAKE_MAX_FREQ_RANGES) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if (count > 0u && freq_ranges == NULL) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if (count > 0u) {
    for (i = 0u; i < count; ++i) {
      if (freq_ranges[i].port > OPERACAKE_PB4 ||
          freq_ranges[i].freq_min > freq_ranges[i].freq_max) {
        return HACKRF_ERROR_INVALID_PARAM;
      }
    }
    memcpy(device->operacake_freq, freq_ranges, count * sizeof(*freq_ranges));
  }
  device->operacake_freq_count = count;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_reset(hackrf_device* device) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  (void)hackrf_stop_rx(device);
  (void)hackrf_stop_tx(device);
  (void)hackrfdk_close(device->core);
  status = hackrfdk_to_hackrf_status(hackrfdk_open(device->core));
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->amp_enabled = 0u;
  device->antenna_enabled = 0u;
  device->tx_flush_pending = false;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_operacake_ranges(
    hackrf_device* device,
    uint8_t* ranges,
    uint8_t num_ranges) {
  int status = check_open_target(device);
  uint8_t i = 0u;

  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if ((num_ranges % 5u) != 0u) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if (ranges == NULL && num_ranges > 0u) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if ((num_ranges / 5u) > HACKRF_OPERACAKE_MAX_FREQ_RANGES) {
    return HACKRF_ERROR_INVALID_PARAM;
  }

  device->operacake_freq_count = (uint8_t)(num_ranges / 5u);
  for (i = 0u; i < device->operacake_freq_count; ++i) {
    uint8_t p = (uint8_t)(i * 5u);
    device->operacake_freq[i].freq_min =
        (uint16_t)(((uint16_t)ranges[p] << 8u) | (uint16_t)ranges[p + 1u]);
    device->operacake_freq[i].freq_max =
        (uint16_t)(((uint16_t)ranges[p + 2u] << 8u) | (uint16_t)ranges[p + 3u]);
    device->operacake_freq[i].port = ranges[p + 4u];
    if (device->operacake_freq[i].port > OPERACAKE_PB4 ||
        device->operacake_freq[i].freq_min > device->operacake_freq[i].freq_max) {
      return HACKRF_ERROR_INVALID_PARAM;
    }
  }
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_clkout_enable(hackrf_device* device, const uint8_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->clkout_enabled = value;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_get_clkin_status(hackrf_device* device, uint8_t* status_out) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || status_out == NULL) {
    return (status_out == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  *status_out = (uint8_t)(device->clkin_signal == CLKIN_SIGNAL_P1 ? 1u : 0u);
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_operacake_gpio_test(
    hackrf_device* device,
    uint8_t address,
    uint16_t* test_result) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || test_result == NULL) {
    return (test_result == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  if (address >= HACKRF_OPERACAKE_MAX_BOARDS) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  *test_result = 0x0000u;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_cpld_checksum(hackrf_device* device, uint32_t* crc) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || crc == NULL) {
    return (crc == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  if (device->cpld_length > 0u) {
    *crc = crc32_update(0u, device->cpld_bitstream, device->cpld_length);
  } else {
    *crc = device->spiflash_crc;
  }
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_ui_enable(hackrf_device* device, const uint8_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->ui_enabled = value;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_start_rx_sweep(
    hackrf_device* device,
    hackrf_sample_block_cb_fn callback,
    void* rx_ctx) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if (!device->sweep_initialized) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  if (callback == NULL) {
    return HACKRF_ERROR_INVALID_PARAM;
  }

  status = hackrfdk_to_hackrf_status(hackrfdk_start_rx(device->core));
  if (status != HACKRF_SUCCESS) {
    return status;
  }

  device->rx_callback = callback;
  device->rx_ctx = rx_ctx;
  device->rx_running = true;
  emit_rx_callback_blocks(device, true);
  return HACKRF_SUCCESS;
}

size_t ADDCALL hackrf_get_transfer_buffer_size(hackrf_device* device) {
  (void)device;
  return (size_t)HACKRFDK_TRANSFER_BUFFER_SIZE;
}

uint32_t ADDCALL hackrf_get_transfer_queue_depth(hackrf_device* device) {
  (void)device;
  return (uint32_t)HACKRFDK_TRANSFER_COUNT;
}

int ADDCALL hackrf_board_rev_read(hackrf_device* device, uint8_t* value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || value == NULL) {
    return (value == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  *value = (uint8_t)BOARD_REV_GSG_HACKRF1_R10;
  return HACKRF_SUCCESS;
}

const char* ADDCALL hackrf_board_rev_name(enum hackrf_board_rev board_rev) {
  switch (board_rev) {
    case BOARD_REV_HACKRF1_OLD:
      return "older than r6";
    case BOARD_REV_HACKRF1_R6:
    case BOARD_REV_GSG_HACKRF1_R6:
      return "r6";
    case BOARD_REV_HACKRF1_R7:
    case BOARD_REV_GSG_HACKRF1_R7:
      return "r7";
    case BOARD_REV_HACKRF1_R8:
    case BOARD_REV_GSG_HACKRF1_R8:
      return "r8";
    case BOARD_REV_HACKRF1_R9:
    case BOARD_REV_GSG_HACKRF1_R9:
      return "r9";
    case BOARD_REV_HACKRF1_R10:
    case BOARD_REV_GSG_HACKRF1_R10:
      return "r10";
    case BOARD_REV_PRALINE_R0_1:
    case BOARD_REV_GSG_PRALINE_R0_1:
      return "r0.1";
    case BOARD_REV_PRALINE_R0_2:
    case BOARD_REV_GSG_PRALINE_R0_2:
      return "r0.2";
    case BOARD_REV_PRALINE_R0_3:
    case BOARD_REV_GSG_PRALINE_R0_3:
      return "r0.3";
    case BOARD_REV_PRALINE_R1_0:
    case BOARD_REV_GSG_PRALINE_R1_0:
      return "r1.0";
    case BOARD_REV_PRALINE_R1_1:
    case BOARD_REV_GSG_PRALINE_R1_1:
      return "r1.1";
    case BOARD_REV_PRALINE_R1_2:
    case BOARD_REV_GSG_PRALINE_R1_2:
      return "r1.2";
    case BOARD_ID_UNRECOGNIZED:
      return "unrecognized";
    case BOARD_ID_UNDETECTED:
      return "undetected";
    default:
      return "unknown";
  }
}

int ADDCALL hackrf_supported_platform_read(hackrf_device* device, uint32_t* value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || value == NULL) {
    return (value == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  *value = HACKRF_PLATFORM_HACKRF1_R9;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_leds(hackrf_device* device, const uint8_t state) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->led_state = state;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_user_bias_t_opts(
    hackrf_device* device,
    hackrf_bias_t_user_settting_req* req) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || req == NULL) {
    return (req == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  device->bias_opts = *req;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_p1_ctrl(hackrf_device* device, const enum p1_ctrl_signal signal) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if (signal < P1_SIGNAL_TRIGGER_IN || signal > P1_SIGNAL_AUX_CLK2) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  device->p1_signal = signal;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_p2_ctrl(hackrf_device* device, const enum p2_ctrl_signal signal) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if (!(signal == P2_SIGNAL_CLK3 || signal == P2_SIGNAL_TRIGGER_IN ||
        signal == P2_SIGNAL_TRIGGER_OUT)) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  device->p2_signal = signal;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_clkin_ctrl(
    hackrf_device* device,
    const enum clkin_ctrl_signal signal) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  if (!(signal == CLKIN_SIGNAL_P1 || signal == CLKIN_SIGNAL_P22)) {
    return HACKRF_ERROR_INVALID_PARAM;
  }
  device->clkin_signal = signal;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_narrowband_filter(hackrf_device* device, const uint8_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->narrowband_filter = value;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_set_fpga_bitstream(hackrf_device* device, const uint8_t index) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->fpga_bitstream = index;
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_radio_read_register(
    hackrf_device* device,
    const uint8_t bank,
    const uint8_t register_number,
    uint64_t* const value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS || value == NULL) {
    return (value == NULL) ? HACKRF_ERROR_INVALID_PARAM : status;
  }
  *value = device->radio_regs[(uint8_t)(bank & 0x0Fu)][register_number];
  return HACKRF_SUCCESS;
}

int ADDCALL hackrf_radio_write_register(
    hackrf_device* device,
    const uint8_t bank,
    const uint8_t register_number,
    const uint64_t value) {
  int status = check_open_target(device);
  if (status != HACKRF_SUCCESS) {
    return status;
  }
  device->radio_regs[(uint8_t)(bank & 0x0Fu)][register_number] = value;
  return HACKRF_SUCCESS;
}
