#ifndef B1_BYTE_RING_H
#define B1_BYTE_RING_H

#include <stdint.h>
#include <string.h>

/* Only copy a checked span. The caller owns the head, count and synchronization.
 * offset < size and length <= size; no whole-frame allocation is required. */
static inline size_t byte_ring_first(size_t size, size_t offset, size_t length)
{
    return length < size - offset ? length : size - offset;
}

static inline void byte_ring_read(const uint8_t *ring, size_t size, size_t offset, uint8_t *dst, size_t length)
{
    size_t first = byte_ring_first(size, offset, length);
    if (first) memcpy(dst, ring + offset, first);
    if (length > first) memcpy(dst + first, ring, length - first);
}

static inline void byte_ring_write(uint8_t *ring, size_t size, size_t offset, const uint8_t *src, size_t length)
{
    size_t first = byte_ring_first(size, offset, length);
    if (first) memcpy(ring + offset, src, first);
    if (length > first) memcpy(ring, src + first, length - first);
}

#endif
