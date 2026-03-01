#ifndef LIBHACKRF_DRIVERKIT_RING_BUFFER_H
#define LIBHACKRF_DRIVERKIT_RING_BUFFER_H

#include <stddef.h>
#include <stdint.h>

#include "libhackrf_driverkit/driver_contract.h"

size_t hackrfdk_ring_required_bytes(uint32_t capacity_bytes);
void hackrfdk_ring_init(void* memory, uint32_t capacity_bytes);

size_t hackrfdk_ring_available_to_read(const void* memory);
size_t hackrfdk_ring_available_to_write(const void* memory);

size_t hackrfdk_ring_write(void* memory, const void* src, size_t byte_count);
size_t hackrfdk_ring_read(void* memory, void* dst, size_t byte_count);

void hackrfdk_ring_record_underrun(void* memory);
void hackrfdk_ring_reset_counters(void* memory);

#endif /* LIBHACKRF_DRIVERKIT_RING_BUFFER_H */

