#ifndef LIBRTLSDR_DRIVERKIT_RING_BUFFER_H
#define LIBRTLSDR_DRIVERKIT_RING_BUFFER_H

#include <stddef.h>
#include <stdint.h>

#include "librtlsdr_driverkit/driver_contract.h"

size_t rtlsdrdk_ring_required_bytes(uint32_t capacity_bytes);
void rtlsdrdk_ring_init(void* memory, uint32_t capacity_bytes);

size_t rtlsdrdk_ring_available_to_read(const void* memory);
size_t rtlsdrdk_ring_available_to_write(const void* memory);

size_t rtlsdrdk_ring_write(void* memory, const void* src, size_t byte_count);
size_t rtlsdrdk_ring_read(void* memory, void* dst, size_t byte_count);

void rtlsdrdk_ring_reset_counters(void* memory);

#endif /* LIBRTLSDR_DRIVERKIT_RING_BUFFER_H */

