#include "l1_cache.h"

#ifdef _KERNEL_MODE
#include <ntddk.h>
static void *pc_alloc_zero(size_t bytes) {
    void *ptr = ExAllocatePoolWithTag(NonPagedPoolNx, bytes, PC_POOL_TAG);
    if (ptr != NULL) {
        RtlZeroMemory(ptr, bytes);
    }
    return ptr;
}
static void pc_free(void *ptr) {
    if (ptr != NULL) {
        ExFreePoolWithTag(ptr, PC_POOL_TAG);
    }
}
#define PC_MEMCPY RtlCopyMemory
#else
#include <stdlib.h>
#include <string.h>
static void *pc_alloc_zero(size_t bytes) {
    return calloc(1, bytes);
}
static void pc_free(void *ptr) {
    free(ptr);
}
#define PC_MEMCPY memcpy
#endif

#define PC_HASH_EMPTY     0u
#define PC_HASH_TOMBSTONE 0xFFFFFFFFu

static int pc_is_pow2(pc_u32 v) {
    return v != 0 && (v & (v - 1)) == 0;
}

static pc_u32 pc_next_pow2(pc_u32 v) {
    pc_u32 p = 1;
    while (p < v && p < 0x80000000u) {
        p <<= 1;
    }
    return p;
}

static pc_u32 pc_hash_block(pc_u64 x) {
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return (pc_u32)(x ^ (x >> 32));
}

static pc_u32 pc_find_slot(const PC_L1_CACHE *cache, pc_u64 block_id) {
    pc_u32 mask = cache->hash_capacity - 1;
    pc_u32 idx = pc_hash_block(block_id) & mask;
    for (pc_u32 step = 0; step < cache->hash_capacity; ++step) {
        pc_u32 entry = cache->hash_table[idx];
        if (entry == PC_HASH_EMPTY) {
            return PC_HASH_TOMBSTONE;
        }
        if (entry != PC_HASH_TOMBSTONE) {
            pc_u32 slot = entry - 1;
            if (cache->slots[slot].valid && cache->slots[slot].block_id == block_id) {
                return slot;
            }
        }
        idx = (idx + 1) & mask;
    }
    return PC_HASH_TOMBSTONE;
}

static void pc_hash_insert(PC_L1_CACHE *cache, pc_u64 block_id, pc_u32 slot_idx) {
    pc_u32 mask = cache->hash_capacity - 1;
    pc_u32 idx = pc_hash_block(block_id) & mask;
    pc_u32 first_tombstone = PC_HASH_TOMBSTONE;
    for (pc_u32 step = 0; step < cache->hash_capacity; ++step) {
        pc_u32 entry = cache->hash_table[idx];
        if (entry == PC_HASH_EMPTY) {
            pc_u32 target = (first_tombstone != PC_HASH_TOMBSTONE) ? first_tombstone : idx;
            cache->hash_table[target] = slot_idx + 1;
            return;
        }
        if (entry == PC_HASH_TOMBSTONE && first_tombstone == PC_HASH_TOMBSTONE) {
            first_tombstone = idx;
        }
        idx = (idx + 1) & mask;
    }
    if (first_tombstone != PC_HASH_TOMBSTONE) {
        cache->hash_table[first_tombstone] = slot_idx + 1;
    }
}

static void pc_hash_remove(PC_L1_CACHE *cache, pc_u64 block_id) {
    pc_u32 mask = cache->hash_capacity - 1;
    pc_u32 idx = pc_hash_block(block_id) & mask;
    for (pc_u32 step = 0; step < cache->hash_capacity; ++step) {
        pc_u32 entry = cache->hash_table[idx];
        if (entry == PC_HASH_EMPTY) {
            return;
        }
        if (entry != PC_HASH_TOMBSTONE) {
            pc_u32 slot = entry - 1;
            if (cache->slots[slot].valid && cache->slots[slot].block_id == block_id) {
                cache->hash_table[idx] = PC_HASH_TOMBSTONE;
                return;
            }
        }
        idx = (idx + 1) & mask;
    }
}

int pc_l1_init(PC_L1_CACHE *cache, pc_u32 block_size, pc_u32 capacity_blocks) {
    if (cache == NULL || !pc_is_pow2(block_size) || capacity_blocks == 0) {
        return -1;
    }

    size_t slots_bytes = (size_t)capacity_blocks * sizeof(PC_L1_SLOT);
    size_t pool_bytes = (size_t)capacity_blocks * (size_t)block_size;
    pc_u32 hash_cap = pc_next_pow2(capacity_blocks * 2u);
    size_t hash_bytes = (size_t)hash_cap * sizeof(pc_u32);

    cache->slots = (PC_L1_SLOT *)pc_alloc_zero(slots_bytes);
    cache->data_pool = (unsigned char *)pc_alloc_zero(pool_bytes);
    cache->hash_table = (pc_u32 *)pc_alloc_zero(hash_bytes);

    if (cache->slots == NULL || cache->data_pool == NULL || cache->hash_table == NULL) {
        pc_l1_destroy(cache);
        return -2;
    }

    cache->block_size = block_size;
    cache->capacity_blocks = capacity_blocks;
    cache->clock_hand = 0;
    cache->valid_count = 0;
    cache->dirty_count = 0;
    cache->hash_capacity = hash_cap;

    for (pc_u32 i = 0; i < hash_cap; ++i) {
        cache->hash_table[i] = PC_HASH_EMPTY;
    }
    pc_l1_reset_stats(cache);
    return 0;
}

void pc_l1_destroy(PC_L1_CACHE *cache) {
    if (cache == NULL) {
        return;
    }
    pc_free(cache->slots);
    pc_free(cache->data_pool);
    pc_free(cache->hash_table);
    cache->slots = NULL;
    cache->data_pool = NULL;
    cache->hash_table = NULL;
    cache->capacity_blocks = 0;
    cache->valid_count = 0;
    cache->dirty_count = 0;
    cache->hash_capacity = 0;
}

int pc_l1_lookup_copy(
    PC_L1_CACHE *cache,
    pc_u64 block_id,
    pc_u32 offset_in_block,
    void *out_buf,
    pc_u32 len
) {
    if (cache == NULL || out_buf == NULL || offset_in_block + len > cache->block_size) {
        return 0;
    }
    cache->stats.read_requests++;
    pc_u32 slot = pc_find_slot(cache, block_id);
    if (slot == PC_HASH_TOMBSTONE) {
        cache->stats.read_misses++;
        return 0;
    }

    cache->slots[slot].referenced = 1;
    PC_MEMCPY(
        out_buf,
        cache->data_pool + ((size_t)slot * (size_t)cache->block_size) + offset_in_block,
        len
    );
    cache->stats.l1_read_hits++;
    return 1;
}

/*
 * Selects an invalid or clean, non-in-flight slot using Clock sweep.
 * Returns slot index, or PC_HASH_TOMBSTONE if every slot is dirty/in-flight.
 */
static pc_u32 pc_select_clock_victim(
    PC_L1_CACHE *cache,
    pc_u64 *evicted_block_id_out,
    void *evicted_data_out,
    int *had_eviction_out
) {
    pc_u32 max_iters = cache->capacity_blocks * 2u;
    if (had_eviction_out != NULL) {
        *had_eviction_out = 0;
    }

    for (pc_u32 iter = 0; iter < max_iters; ++iter) {
        pc_u32 idx = cache->clock_hand;
        cache->clock_hand = (idx + 1) % cache->capacity_blocks;
        PC_L1_SLOT *s = &cache->slots[idx];
        if (!s->valid) {
            return idx;
        }
        /* Invariant: never evict a dirty or flushing slot. */
        if (s->dirty || s->flush_in_flight) {
            continue;
        }
        if (s->referenced) {
            s->referenced = 0;
        } else {
            if (evicted_block_id_out != NULL) {
                *evicted_block_id_out = s->block_id;
            }
            if (evicted_data_out != NULL) {
                PC_MEMCPY(
                    evicted_data_out,
                    cache->data_pool + ((size_t)idx * (size_t)cache->block_size),
                    cache->block_size
                );
            }
            if (had_eviction_out != NULL) {
                *had_eviction_out = 1;
            }
            pc_hash_remove(cache, s->block_id);
            s->valid = 0;
            cache->valid_count--;
            cache->stats.evictions++;
            return idx;
        }
    }
    return PC_HASH_TOMBSTONE;
}

int pc_l1_insert_ex(
    PC_L1_CACHE *cache,
    pc_u64 block_id,
    const void *block_data,
    int is_dirty,
    pc_u64 now_ms,
    pc_u64 *evicted_block_id_out,
    void *evicted_data_out,
    int *had_eviction_out
) {
    if (cache == NULL || block_data == NULL) {
        return -2;
    }
    if (had_eviction_out != NULL) {
        *had_eviction_out = 0;
    }

    pc_u32 existing = pc_find_slot(cache, block_id);
    pc_u32 slot;
    if (existing != PC_HASH_TOMBSTONE) {
        slot = existing;
    } else {
        slot = pc_select_clock_victim(
            cache,
            evicted_block_id_out,
            evicted_data_out,
            had_eviction_out
        );
        if (slot == PC_HASH_TOMBSTONE) {
            return -1;
        }
        cache->slots[slot].block_id = block_id;
        cache->slots[slot].valid = 1;
        cache->slots[slot].dirty = 0;
        cache->slots[slot].flush_in_flight = 0;
        cache->slots[slot].write_seq = 0;
        cache->slots[slot].dirty_since_ms = 0;
        cache->valid_count++;
        pc_hash_insert(cache, block_id, slot);
    }

    PC_L1_SLOT *s = &cache->slots[slot];
    s->referenced = 1;
    s->write_seq++;
    PC_MEMCPY(
        cache->data_pool + ((size_t)slot * (size_t)cache->block_size),
        block_data,
        cache->block_size
    );

    if (is_dirty) {
        if (!s->dirty) {
            s->dirty = 1;
            s->dirty_since_ms = now_ms;
            cache->dirty_count++;
        } else if (!s->flush_in_flight) {
            /* Previous dirty write was absorbed in L1 before hitting the disk. */
            cache->stats.coalesced_write_blocks++;
        }
    } else if (s->dirty) {
        s->dirty = 0;
        s->dirty_since_ms = 0;
        if (cache->dirty_count > 0) {
            cache->dirty_count--;
        }
    }
    return 0;
}

void pc_l1_insert(PC_L1_CACHE *cache, pc_u64 block_id, const void *block_data) {
    (void)pc_l1_insert_ex(cache, block_id, block_data, 0, 0, NULL, NULL, NULL);
}

int pc_l1_update_existing(
    PC_L1_CACHE *cache,
    pc_u64 block_id,
    pc_u32 offset_in_block,
    const void *data,
    pc_u32 len,
    int mark_dirty,
    pc_u64 now_ms
) {
    if (cache == NULL || data == NULL || offset_in_block + len > cache->block_size) {
        return 0;
    }
    pc_u32 slot = pc_find_slot(cache, block_id);
    if (slot == PC_HASH_TOMBSTONE) {
        return 0;
    }

    PC_L1_SLOT *s = &cache->slots[slot];
    s->referenced = 1;
    s->write_seq++;
    PC_MEMCPY(
        cache->data_pool + ((size_t)slot * (size_t)cache->block_size) + offset_in_block,
        data,
        len
    );
    if (mark_dirty) {
        if (!s->dirty) {
            s->dirty = 1;
            s->dirty_since_ms = now_ms;
            cache->dirty_count++;
        } else if (!s->flush_in_flight) {
            cache->stats.coalesced_write_blocks++;
        }
    }
    return 1;
}

int pc_l1_claim_due_dirty(
    PC_L1_CACHE *cache,
    pc_u64 now_ms,
    pc_u32 latency_ms,
    int force_all,
    pc_u64 *out_block_id,
    pc_u32 *out_write_seq,
    void *out_buf
) {
    if (cache == NULL || cache->dirty_count == 0 || out_block_id == NULL || out_buf == NULL) {
        return 0;
    }

    pc_u32 best_slot = PC_HASH_TOMBSTONE;
    pc_u64 best_block_id = 0;

    for (pc_u32 i = 0; i < cache->capacity_blocks; ++i) {
        const PC_L1_SLOT *s = &cache->slots[i];
        if (!s->valid || !s->dirty || s->flush_in_flight) {
            continue;
        }
        if (!force_all) {
            pc_u64 age = (now_ms >= s->dirty_since_ms) ? (now_ms - s->dirty_since_ms) : 0;
            if (age < (pc_u64)latency_ms) {
                continue;
            }
        }
        if (best_slot == PC_HASH_TOMBSTONE || s->block_id < best_block_id) {
            best_slot = i;
            best_block_id = s->block_id;
        }
    }

    if (best_slot == PC_HASH_TOMBSTONE) {
        return 0;
    }

    PC_L1_SLOT *chosen = &cache->slots[best_slot];
    chosen->flush_in_flight = 1;
    *out_block_id = chosen->block_id;
    if (out_write_seq != NULL) {
        *out_write_seq = chosen->write_seq;
    }
    PC_MEMCPY(
        out_buf,
        cache->data_pool + ((size_t)best_slot * (size_t)cache->block_size),
        cache->block_size
    );
    return 1;
}

void pc_l1_complete_dirty_flush(
    PC_L1_CACHE *cache,
    pc_u64 block_id,
    pc_u32 write_seq,
    int success
) {
    if (cache == NULL) {
        return;
    }
    pc_u32 slot = pc_find_slot(cache, block_id);
    if (slot == PC_HASH_TOMBSTONE) {
        return;
    }
    PC_L1_SLOT *s = &cache->slots[slot];
    s->flush_in_flight = 0;
    /* Only clear dirty if no newer write modified this slot while flushing. */
    if (success && s->dirty && s->write_seq == write_seq) {
        s->dirty = 0;
        s->dirty_since_ms = 0;
        if (cache->dirty_count > 0) {
            cache->dirty_count--;
        }
        cache->stats.deferred_flushes++;
    }
}

int pc_l1_has_dirty(const PC_L1_CACHE *cache) {
    return (cache != NULL && cache->dirty_count > 0) ? 1 : 0;
}

pc_u32 pc_l1_dirty_count(const PC_L1_CACHE *cache) {
    return (cache != NULL) ? cache->dirty_count : 0u;
}

void pc_l1_invalidate_range(PC_L1_CACHE *cache, pc_u64 offset, pc_u64 len, int is_trim) {
    if (cache == NULL || len == 0) {
        return;
    }
    if (is_trim) {
        cache->stats.trim_invalidations++;
    } else {
        cache->stats.write_requests++;
    }

    pc_u64 bs = (pc_u64)cache->block_size;
    pc_u64 first = offset / bs;
    pc_u64 last = (offset + len - 1) / bs;

    for (pc_u64 b = first; b <= last; ++b) {
        pc_u32 slot = pc_find_slot(cache, b);
        if (slot != PC_HASH_TOMBSTONE) {
            PC_L1_SLOT *s = &cache->slots[slot];
            if (s->dirty && cache->dirty_count > 0) {
                cache->dirty_count--;
            }
            pc_hash_remove(cache, b);
            s->valid = 0;
            s->referenced = 0;
            s->dirty = 0;
            s->flush_in_flight = 0;
            s->dirty_since_ms = 0;
            cache->valid_count--;
            if (!is_trim) {
                cache->stats.write_invalidations++;
            }
        }
    }
}

void pc_l1_flush_all(PC_L1_CACHE *cache) {
    if (cache == NULL) {
        return;
    }
    if (cache->dirty_count == 0) {
        for (pc_u32 i = 0; i < cache->capacity_blocks; ++i) {
            cache->slots[i].valid = 0;
            cache->slots[i].referenced = 0;
            cache->slots[i].dirty = 0;
            cache->slots[i].flush_in_flight = 0;
            cache->slots[i].dirty_since_ms = 0;
        }
        for (pc_u32 i = 0; i < cache->hash_capacity; ++i) {
            cache->hash_table[i] = PC_HASH_EMPTY;
        }
        cache->clock_hand = 0;
        cache->valid_count = 0;
        return;
    }

    /* When dirty blocks remain, drop only clean non-in-flight entries. */
    for (pc_u32 i = 0; i < cache->capacity_blocks; ++i) {
        PC_L1_SLOT *s = &cache->slots[i];
        if (s->valid && !s->dirty && !s->flush_in_flight) {
            pc_hash_remove(cache, s->block_id);
            s->valid = 0;
            s->referenced = 0;
            if (cache->valid_count > 0) {
                cache->valid_count--;
            }
        }
    }
}

void pc_l1_reset_stats(PC_L1_CACHE *cache) {
    if (cache == NULL) {
        return;
    }
    cache->stats.read_requests = 0;
    cache->stats.write_requests = 0;
    cache->stats.l1_read_hits = 0;
    cache->stats.read_misses = 0;
    cache->stats.write_invalidations = 0;
    cache->stats.trim_invalidations = 0;
    cache->stats.evictions = 0;
    cache->stats.valid_blocks = cache->valid_count;
    cache->stats.capacity_blocks = cache->capacity_blocks;
    cache->stats.block_size = cache->block_size;
    cache->stats.reserved = 0;
    cache->stats.l2_read_hits = 0;
    cache->stats.l2_demotions = 0;
    cache->stats.l2_valid_blocks = 0;
    cache->stats.l2_capacity_blocks = 0;
    cache->stats.dirty_blocks = cache->dirty_count;
    cache->stats.deferred_flushes = 0;
    cache->stats.l2_attached = 0;
    cache->stats.defer_latency_ms = 0;
    cache->stats.coalesced_write_blocks = 0;
}

void pc_l1_get_stats(const PC_L1_CACHE *cache, PC_CACHE_STATS *out_stats) {
    if (cache == NULL || out_stats == NULL) {
        return;
    }
    *out_stats = cache->stats;
    out_stats->valid_blocks = cache->valid_count;
    out_stats->capacity_blocks = cache->capacity_blocks;
    out_stats->block_size = cache->block_size;
    out_stats->dirty_blocks = cache->dirty_count;
}

pc_u32 pc_l1_dump_entries(const PC_L1_CACHE *cache, PC_DUMP_ENTRY *out, pc_u32 max_entries) {
    if (cache == NULL || out == NULL || max_entries == 0u) {
        return 0u;
    }
    pc_u32 count = 0u;
    for (pc_u32 i = 0; i < cache->capacity_blocks && count < max_entries; ++i) {
        const PC_L1_SLOT *s = &cache->slots[i];
        if (!s->valid) {
            continue;
        }
        pc_u32 flags = 0u;
        if (s->referenced) flags |= 1u;
        if (s->dirty) flags |= 2u;
        if (s->flush_in_flight) flags |= 4u;
        out[count].block_id = s->block_id;
        out[count].flags = flags;
        out[count].reserved = 0u;
        count++;
    }
    return count;
}
