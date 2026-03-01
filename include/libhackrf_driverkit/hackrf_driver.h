#ifndef LIBHACKRF_DRIVERKIT_HACKRF_DRIVER_H
#define LIBHACKRF_DRIVERKIT_HACKRF_DRIVER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "libhackrf_driverkit/driver_contract.h"
#include "libhackrf_driverkit/ring_buffer.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*hackrfdk_control_transfer_fn)(
    void* ctx,
    bool direction_in,
    uint8_t request,
    uint16_t value,
    uint16_t index,
    void* data,
    uint16_t length);

typedef struct hackrfdk_transport {
    void* ctx;
    hackrfdk_control_transfer_fn control_transfer;
} hackrfdk_transport_t;

typedef enum hackrfdk_status {
    HACKRFDK_STATUS_OK = 0,
    HACKRFDK_STATUS_BAD_ARG = -1,
    HACKRFDK_STATUS_IO = -2,
    HACKRFDK_STATUS_STATE = -3,
    HACKRFDK_STATUS_NOMEM = -4,
} hackrfdk_status_t;

typedef struct hackrfdk_device hackrfdk_device_t;

int hackrfdk_device_create(
    hackrfdk_device_t** out_device,
    const hackrfdk_transport_t* transport,
    uint32_t rx_capacity_bytes,
    uint32_t tx_capacity_bytes);

void hackrfdk_device_destroy(hackrfdk_device_t* device);

int hackrfdk_open(hackrfdk_device_t* device);
int hackrfdk_close(hackrfdk_device_t* device);

int hackrfdk_set_freq(hackrfdk_device_t* device, uint64_t freq_hz);
int hackrfdk_set_sample_rate_manual(hackrfdk_device_t* device, uint32_t freq_hz, uint32_t divider);
int hackrfdk_set_lna_gain(hackrfdk_device_t* device, uint32_t gain_db);
int hackrfdk_set_vga_gain(hackrfdk_device_t* device, uint32_t gain_db);
int hackrfdk_set_txvga_gain(hackrfdk_device_t* device, uint32_t gain_db);
int hackrfdk_set_amp_enable(hackrfdk_device_t* device, bool enabled);
int hackrfdk_set_antenna_enable(hackrfdk_device_t* device, bool enabled);

int hackrfdk_start_rx(hackrfdk_device_t* device);
int hackrfdk_stop_rx(hackrfdk_device_t* device);
int hackrfdk_start_tx(hackrfdk_device_t* device);
int hackrfdk_stop_tx(hackrfdk_device_t* device);

size_t hackrfdk_write_rx_samples(hackrfdk_device_t* device, const void* src, size_t byte_count);
size_t hackrfdk_read_rx_samples(hackrfdk_device_t* device, void* dst, size_t byte_count);

size_t hackrfdk_write_tx_samples(hackrfdk_device_t* device, const void* src, size_t byte_count);
size_t hackrfdk_read_tx_samples(hackrfdk_device_t* device, void* dst, size_t byte_count);

int hackrfdk_get_stats(const hackrfdk_device_t* device, hackrfdk_stream_stats_t* out_stats);
const void* hackrfdk_get_rx_ring_memory(const hackrfdk_device_t* device);
const void* hackrfdk_get_tx_ring_memory(const hackrfdk_device_t* device);

#ifdef __cplusplus
}
#endif

#endif /* LIBHACKRF_DRIVERKIT_HACKRF_DRIVER_H */

