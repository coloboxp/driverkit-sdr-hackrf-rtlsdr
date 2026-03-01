#include "libhackrf_driverkit/ring_buffer.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdlib.h>

int main(void) {
  const uint8_t payload_a[10] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
  const uint8_t payload_b[12] = {10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21};
  uint8_t out[16] = {0};

  const size_t bytes = hackrfdk_ring_required_bytes(16u);
  void* memory = calloc(1, bytes);
  hackrfdk_ring_layout_t* ring = (hackrfdk_ring_layout_t*)memory;

  assert(memory != 0);
  hackrfdk_ring_init(memory, 16u);
  assert(hackrfdk_ring_required_bytes(16u) == sizeof(hackrfdk_ring_layout_t) + 16u);
  assert(hackrfdk_ring_available_to_read(memory) == 0u);
  assert(hackrfdk_ring_available_to_write(memory) == 15u);

  assert(hackrfdk_ring_write(memory, payload_a, sizeof(payload_a)) == sizeof(payload_a));
  assert(hackrfdk_ring_available_to_read(memory) == sizeof(payload_a));

  assert(hackrfdk_ring_read(memory, out, 4u) == 4u);
  assert(out[0] == 0u && out[1] == 1u && out[2] == 2u && out[3] == 3u);
  assert(hackrfdk_ring_available_to_read(memory) == 6u);

  assert(hackrfdk_ring_write(memory, payload_b, sizeof(payload_b)) == 9u);
  assert(atomic_load_explicit(&ring->overrun_events, memory_order_relaxed) == 1u);
  assert(atomic_load_explicit(&ring->dropped_bytes, memory_order_relaxed) == 3u);

  assert(hackrfdk_ring_read(memory, out, sizeof(out)) == 15u);
  assert(atomic_load_explicit(&ring->underrun_events, memory_order_relaxed) == 1u);

  hackrfdk_ring_record_underrun(memory);
  assert(atomic_load_explicit(&ring->underrun_events, memory_order_relaxed) == 2u);

  hackrfdk_ring_reset_counters(memory);
  assert(atomic_load_explicit(&ring->overrun_events, memory_order_relaxed) == 0u);
  assert(atomic_load_explicit(&ring->dropped_bytes, memory_order_relaxed) == 0u);
  assert(atomic_load_explicit(&ring->underrun_events, memory_order_relaxed) == 0u);

  assert(hackrfdk_ring_available_to_read(0) == 0u);
  assert(hackrfdk_ring_available_to_write(0) == 0u);
  assert(hackrfdk_ring_write(0, payload_a, sizeof(payload_a)) == 0u);
  assert(hackrfdk_ring_read(0, out, sizeof(out)) == 0u);

  free(memory);
  return 0;
}
