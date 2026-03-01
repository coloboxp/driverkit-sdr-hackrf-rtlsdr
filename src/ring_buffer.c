#include "libhackrf_driverkit/ring_buffer.h"

#include <limits.h>
#include <stdatomic.h>
#include <string.h>

static hackrfdk_ring_layout_t* as_ring(void* memory) {
  return (hackrfdk_ring_layout_t*)memory;
}

static const hackrfdk_ring_layout_t* as_const_ring(const void* memory) {
  return (const hackrfdk_ring_layout_t*)memory;
}

static uint8_t* ring_data(hackrfdk_ring_layout_t* ring) {
  return (uint8_t*)(ring + 1);
}

static const uint8_t* ring_data_const(const hackrfdk_ring_layout_t* ring) {
  return (const uint8_t*)(ring + 1);
}

static size_t min_size(size_t a, size_t b) {
  return a < b ? a : b;
}

static uint32_t ring_distance(uint32_t read_offset, uint32_t write_offset, uint32_t capacity) {
  if (write_offset >= read_offset) {
    return write_offset - read_offset;
  }
  return (capacity - read_offset) + write_offset;
}

size_t hackrfdk_ring_required_bytes(uint32_t capacity_bytes) {
  if ((size_t)capacity_bytes > (SIZE_MAX - sizeof(hackrfdk_ring_layout_t))) {
    return 0u;
  }
  return sizeof(hackrfdk_ring_layout_t) + (size_t)capacity_bytes;
}

void hackrfdk_ring_init(void* memory, uint32_t capacity_bytes) {
  hackrfdk_ring_layout_t* ring = 0;

  if (memory == 0) {
    return;
  }

  ring = as_ring(memory);
  memset(ring, 0, sizeof(*ring));
  ring->capacity_bytes = capacity_bytes;
  atomic_store_explicit(&ring->write_offset, 0u, memory_order_relaxed);
  atomic_store_explicit(&ring->read_offset, 0u, memory_order_relaxed);
  atomic_store_explicit(&ring->dropped_bytes, 0u, memory_order_relaxed);
  atomic_store_explicit(&ring->overrun_events, 0u, memory_order_relaxed);
  atomic_store_explicit(&ring->underrun_events, 0u, memory_order_relaxed);
}

size_t hackrfdk_ring_available_to_read(const void* memory) {
  const hackrfdk_ring_layout_t* ring = 0;
  uint32_t write_offset = 0;
  uint32_t read_offset = 0;

  if (memory == 0) {
    return 0;
  }

  ring = as_const_ring(memory);
  if (ring->capacity_bytes < 2u) {
    return 0;
  }

  write_offset = atomic_load_explicit(&ring->write_offset, memory_order_acquire);
  read_offset = atomic_load_explicit(&ring->read_offset, memory_order_relaxed);
  return ring_distance(read_offset, write_offset, ring->capacity_bytes);
}

size_t hackrfdk_ring_available_to_write(const void* memory) {
  const hackrfdk_ring_layout_t* ring = 0;
  size_t used = 0;

  if (memory == 0) {
    return 0;
  }

  ring = as_const_ring(memory);
  if (ring->capacity_bytes < 2u) {
    return 0;
  }

  used = hackrfdk_ring_available_to_read(memory);
  return (size_t)ring->capacity_bytes - used - 1u;
}

size_t hackrfdk_ring_write(void* memory, const void* src, size_t byte_count) {
  hackrfdk_ring_layout_t* ring = 0;
  uint8_t* data = 0;
  uint32_t write_offset = 0;
  size_t available = 0;
  size_t to_write = 0;
  size_t first_chunk = 0;

  if (memory == 0 || (src == 0 && byte_count > 0)) {
    return 0;
  }

  ring = as_ring(memory);
  if (ring->capacity_bytes < 2u) {
    return 0;
  }

  available = hackrfdk_ring_available_to_write(memory);
  to_write = min_size(byte_count, available);
  data = ring_data(ring);

  write_offset = atomic_load_explicit(&ring->write_offset, memory_order_relaxed);
  first_chunk = min_size(to_write, (size_t)ring->capacity_bytes - write_offset);

  if (first_chunk > 0) {
    memcpy(data + write_offset, src, first_chunk);
  }
  if (to_write > first_chunk) {
    const uint8_t* src_bytes = (const uint8_t*)src;
    memcpy(data, src_bytes + first_chunk, to_write - first_chunk);
  }

  atomic_store_explicit(
      &ring->write_offset,
      (uint32_t)((write_offset + to_write) % ring->capacity_bytes),
      memory_order_release);

  if (to_write < byte_count) {
    atomic_fetch_add_explicit(
        &ring->dropped_bytes,
        (uint64_t)(byte_count - to_write),
        memory_order_relaxed);
    atomic_fetch_add_explicit(&ring->overrun_events, 1u, memory_order_relaxed);
  }

  return to_write;
}

size_t hackrfdk_ring_read(void* memory, void* dst, size_t byte_count) {
  hackrfdk_ring_layout_t* ring = 0;
  const uint8_t* data = 0;
  uint32_t read_offset = 0;
  size_t available = 0;
  size_t to_read = 0;
  size_t first_chunk = 0;

  if (memory == 0 || (dst == 0 && byte_count > 0)) {
    return 0;
  }

  ring = as_ring(memory);
  if (ring->capacity_bytes < 2u) {
    return 0;
  }

  available = hackrfdk_ring_available_to_read(memory);
  to_read = min_size(byte_count, available);
  data = ring_data_const(ring);

  read_offset = atomic_load_explicit(&ring->read_offset, memory_order_relaxed);
  first_chunk = min_size(to_read, (size_t)ring->capacity_bytes - read_offset);

  if (first_chunk > 0) {
    memcpy(dst, data + read_offset, first_chunk);
  }
  if (to_read > first_chunk) {
    uint8_t* dst_bytes = (uint8_t*)dst;
    memcpy(dst_bytes + first_chunk, data, to_read - first_chunk);
  }

  atomic_store_explicit(
      &ring->read_offset,
      (uint32_t)((read_offset + to_read) % ring->capacity_bytes),
      memory_order_release);

  if (to_read < byte_count) {
    atomic_fetch_add_explicit(&ring->underrun_events, 1u, memory_order_relaxed);
  }

  return to_read;
}

void hackrfdk_ring_record_underrun(void* memory) {
  hackrfdk_ring_layout_t* ring = 0;

  if (memory == 0) {
    return;
  }

  ring = as_ring(memory);
  atomic_fetch_add_explicit(&ring->underrun_events, 1u, memory_order_relaxed);
}

void hackrfdk_ring_reset_counters(void* memory) {
  hackrfdk_ring_layout_t* ring = 0;

  if (memory == 0) {
    return;
  }

  ring = as_ring(memory);
  atomic_store_explicit(&ring->dropped_bytes, 0u, memory_order_relaxed);
  atomic_store_explicit(&ring->overrun_events, 0u, memory_order_relaxed);
  atomic_store_explicit(&ring->underrun_events, 0u, memory_order_relaxed);
}
