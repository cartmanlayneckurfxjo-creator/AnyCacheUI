#pragma once

#include <stddef.h>
#include "../include/pc_ioctl.h"

#ifdef _KERNEL_MODE
#include <ntddk.h>
#else
#include <stdint.h>
#endif

/*
 * Fixed-slot L1 block cache with Clock eviction, dirty tracking (M5),
 * and clean victim export for L2 demotion (M4).
 * Zero dynamic allocation on read/write hot paths.
 *
 * Caller is responsible for synchronization (KSPIN_LOCK at DISPATCH_LEVEL
 * in kernel mode).
 */

typedef struct _PC_L1_SLOT {
    pc_u64 block_id;
    pc_u32 valid;
    pc_u32 referenced;
    pc_u32 dirty;
    pc_u32 flush_in_flight;
    pc_u32 write_seq;
    pc_u32 reserved;
    pc_u64 dirty_since_ms;
} PC_L1_SLOT;

typedef struct _PC_L1_CACHE {
    pc_u32 block_size;
    pc_u32 capacity_blocks;
    pc_u32 clock_hand;
    pc_u32 valid_count;
    pc_u32 dirty_count;
    pc_u32 reserved;
    PC_L1_SLOT *slots;
    unsigned char *data_pool;
    /* Open-addressed hash table: stores (slot_index + 1), 0 = empty, ~0u = tombstone */
    pc_u32 *hash_table;
    pc_u32 hash_capacity;
    PC_CACHE_STATS stats;
} PC_L1_CACHE;

/* Returns 0 on success, negative value on invalid arguments or allocation failure. */
int pc_l1_init(PC_L1_CACHE *cache, pc_u32 block_size, pc_u32 capacity_blocks);
void pc_l1_destroy(PC_L1_CACHE *cache);

/*
 * Looks up a byte slice within a single block.
 * Returns 1 on hit (bytes copied into out_buf), 0 on miss.
 */
int pc_l1_lookup_copy(
    PC_L1_CACHE *cache,
    pc_u64 block_id,
    pc_u32 offset_in_block,
    void *out_buf,
    pc_u32 len
);

/* Inserts or updates a clean full block of size cache->block_size. */
void pc_l1_insert(PC_L1_CACHE *cache, pc_u64 block_id, const void *block_data);

/*
 * Extended insert supporting M4 clean victim export and M5 dirty marking.
 * Never evicts a dirty or flush_in_flight slot.
 *
 * Returns:
 *   0 on success
 *  -1 if cache is full of dirty/in-flight blocks (caller should pass through)
 *  -2 on invalid parameters
 */
int pc_l1_insert_ex(
    PC_L1_CACHE *cache,
    pc_u64 block_id,
    const void *block_data,
    int is_dirty,
    pc_u64 now_ms,
    pc_u64 *evicted_block_id_out,
    void *evicted_data_out,
    int *had_eviction_out
);

/*
 * Updates an already-cached block slice in place (for partial writes in DeferWrite).
 * Returns 1 if block was present and updated, 0 if miss.
 */
int pc_l1_update_existing(
    PC_L1_CACHE *cache,
    pc_u64 block_id,
    pc_u32 offset_in_block,
    const void *data,
    pc_u32 len,
    int mark_dirty,
    pc_u64 now_ms
);

/*
 * Selects a due dirty block (oldest/lowest block_id among due), marks it
 * flush_in_flight = 1, and copies its contents into out_buf.
 * Returns 1 if a block was selected, 0 if none due.
 */
int pc_l1_claim_due_dirty(
    PC_L1_CACHE *cache,
    pc_u64 now_ms,
    pc_u32 latency_ms,
    int force_all,
    pc_u64 *out_block_id,
    pc_u32 *out_write_seq,
    void *out_buf
);

/* Completes an in-flight dirty flush claimed by pc_l1_claim_due_dirty. */
void pc_l1_complete_dirty_flush(
    PC_L1_CACHE *cache,
    pc_u64 block_id,
    pc_u32 write_seq,
    int success
);

int pc_l1_has_dirty(const PC_L1_CACHE *cache);
pc_u32 pc_l1_dirty_count(const PC_L1_CACHE *cache);

/* Invalidates all cached blocks overlapping [offset, offset + len). */
void pc_l1_invalidate_range(PC_L1_CACHE *cache, pc_u64 offset, pc_u64 len, int is_trim);

/* Invalidates all CLEAN cached blocks (leaves dirty blocks intact for flush). */
void pc_l1_flush_all(PC_L1_CACHE *cache);

void pc_l1_reset_stats(PC_L1_CACHE *cache);
void pc_l1_get_stats(const PC_L1_CACHE *cache, PC_CACHE_STATS *out_stats);

/* Copies up to max_entries valid L1 slot metadata records for the Cache Explorer. */
pc_u32 pc_l1_dump_entries(const PC_L1_CACHE *cache, PC_DUMP_ENTRY *out, pc_u32 max_entries);
