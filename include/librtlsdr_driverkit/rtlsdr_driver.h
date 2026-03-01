#ifndef LIBRTLSDR_DRIVERKIT_RTLSDR_DRIVER_H
#define LIBRTLSDR_DRIVERKIT_RTLSDR_DRIVER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "librtlsdr_driverkit/driver_contract.h"
#include "librtlsdr_driverkit/ring_buffer.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*rtlsdrdk_control_transfer_fn)(
    void* ctx,
    bool direction_in,
    uint8_t request,
    uint16_t value,
    uint16_t index,
    void* data,
    uint16_t length);

typedef int (*rtlsdrdk_tuner_set_center_freq_fn)(void* ctx, uint32_t freq_hz);
typedef int (*rtlsdrdk_tuner_set_gain_mode_fn)(void* ctx, int manual_mode);
typedef int (*rtlsdrdk_tuner_set_gain_fn)(void* ctx, int gain_tenth_db);

typedef struct rtlsdrdk_transport {
  void* ctx;
  rtlsdrdk_control_transfer_fn control_transfer;
  rtlsdrdk_tuner_set_center_freq_fn tuner_set_center_freq;
  rtlsdrdk_tuner_set_gain_mode_fn tuner_set_gain_mode;
  rtlsdrdk_tuner_set_gain_fn tuner_set_gain;
} rtlsdrdk_transport_t;

typedef enum rtlsdrdk_status {
  RTLSDRDK_STATUS_OK = 0,
  RTLSDRDK_STATUS_BAD_ARG = -1,
  RTLSDRDK_STATUS_IO = -2,
  RTLSDRDK_STATUS_STATE = -3,
  RTLSDRDK_STATUS_NOMEM = -4,
} rtlsdrdk_status_t;

typedef struct rtlsdrdk_device rtlsdrdk_device_t;

int rtlsdrdk_device_create(
    rtlsdrdk_device_t** out_device,
    const rtlsdrdk_transport_t* transport,
    uint32_t rx_capacity_bytes);

void rtlsdrdk_device_destroy(rtlsdrdk_device_t* device);

int rtlsdrdk_open(rtlsdrdk_device_t* device);
int rtlsdrdk_close(rtlsdrdk_device_t* device);

int rtlsdrdk_set_center_freq(rtlsdrdk_device_t* device, uint32_t freq_hz);
int rtlsdrdk_set_sample_rate(rtlsdrdk_device_t* device, uint32_t sample_rate_hz);
int rtlsdrdk_set_tuner_gain_mode(rtlsdrdk_device_t* device, int manual_mode);
int rtlsdrdk_set_tuner_gain(rtlsdrdk_device_t* device, int gain_tenth_db);

uint32_t rtlsdrdk_get_center_freq(const rtlsdrdk_device_t* device);
uint32_t rtlsdrdk_get_sample_rate(const rtlsdrdk_device_t* device);
int rtlsdrdk_get_tuner_gain_mode(const rtlsdrdk_device_t* device);
int rtlsdrdk_get_tuner_gain(const rtlsdrdk_device_t* device);

int rtlsdrdk_reset_buffer(rtlsdrdk_device_t* device);
int rtlsdrdk_start_rx(rtlsdrdk_device_t* device);
int rtlsdrdk_stop_rx(rtlsdrdk_device_t* device);

size_t rtlsdrdk_write_rx_samples(rtlsdrdk_device_t* device, const void* src, size_t byte_count);
size_t rtlsdrdk_read_rx_samples(rtlsdrdk_device_t* device, void* dst, size_t byte_count);

int rtlsdrdk_get_stats(const rtlsdrdk_device_t* device, rtlsdrdk_stream_stats_t* out_stats);
const void* rtlsdrdk_get_rx_ring_memory(const rtlsdrdk_device_t* device);

#ifdef __cplusplus
}
#endif

#endif /* LIBRTLSDR_DRIVERKIT_RTLSDR_DRIVER_H */
