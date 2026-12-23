#pragma once

#include <stddef.h>
#include "../include/pc_ioctl.h"

/*
 * M4 Clean-Room L2 Persistent Cache Format & Runtime Contract.
 *
 * Matches engine/src/l2.rs byte-for-byte so offline user-mode tools and the
 * kernel L2 backing file/partition share one on-disk layout.
 */

#define PC_L2_MAGIC_BYTES      "PCL2CACH"
#define PC_L2_FORMAT_VERSION   1u
#define PC_L2_HEADER_SIZE      64u
#define PC_L2_INDEX_ENTRY_SIZE 20u /* block_id (8) + slot (4) + last_used (8) */

#pragma pack(push, 1)
typedef struct _PC_L2_HEADER {
    unsigned char magic[8];
    pc_u32 version;
    pc_u32 block_size;
    pc_u32 capacity_blocks;
    unsigned char clean_shutdown;
    unsigned char flags[3];
    pc_u32 entry_count;
    pc_u64 generation;
    pc_u32 index_crc32;
    pc_u32 header_crc32;
    unsigned char reserved[20];
} PC_L2_HEADER;

typedef struct _PC_L2_INDEX_ENTRY {
    pc_u64 block_id;
    pc_u32 slot;
    pc_u64 last_used;
} PC_L2_INDEX_ENTRY;
#pragma pack(pop)

/* IEEE CRC32 matching engine/src/l2.rs */
pc_u32 pc_l2_crc32(const void *data, size_t len);

/* Encodes a 64-byte little-endian L2 header with header CRC32. */
void pc_l2_encode_header(
    unsigned char out[PC_L2_HEADER_SIZE],
    pc_u32 block_size,
    pc_u32 capacity_blocks,
    int clean_shutdown,
    pc_u32 entry_count,
    pc_u64 generation,
    pc_u32 index_crc32
);

/* Validates magic, version, geometry, clean_shutdown=1, entry bounds, and CRC32. Returns 1 if valid. */
int pc_l2_validate_header(
    const unsigned char header[PC_L2_HEADER_SIZE],
    pc_u32 expected_block_size,
    pc_u32 expected_capacity_blocks,
    PC_L2_HEADER *parsed_out
);

/* Little-endian index entry helpers (shared by kernel runtime and tests). */
void pc_l2_encode_index_entry(unsigned char out[PC_L2_INDEX_ENTRY_SIZE], pc_u64 block_id, pc_u32 slot, pc_u64 last_used);
void pc_l2_decode_index_entry(const unsigned char in[PC_L2_INDEX_ENTRY_SIZE], pc_u64 *block_id, pc_u32 *slot, pc_u64 *last_used);

#ifdef _KERNEL_MODE
#include <ntddk.h>

typedef struct _PC_L2_SLOT_META {
    pc_u64 block_id;
    pc_u64 last_used;
    pc_u32 valid;
    pc_u32 reserved;
} PC_L2_SLOT_META;

/*
 * Kernel M4 clean-only L2 backing store (PASSIVE_LEVEL I/O only).
 * Synchronized internally via KMUTEX.
 */
typedef struct _PC_L2_STORE {
    KMUTEX lock;
    HANDLE file_handle;
    BOOLEAN attached;
    BOOLEAN dirty_metadata;
    pc_u32 block_size;
    pc_u32 capacity_blocks;
    pc_u32 entry_count;
    pc_u64 generation;
    pc_u64 clock;
    pc_u64 read_hits;
    pc_u64 demotions;
    pc_u64 recovered_entries;
    PC_L2_SLOT_META *slots;
    pc_u32 *hash_table;
    pc_u32 hash_capacity;
} PC_L2_STORE;

VOID pc_l2_store_init_empty(PC_L2_STORE *store);
NTSTATUS pc_l2_store_open(
    PC_L2_STORE *store,
    PCUNICODE_STRING nt_path,
    pc_u32 block_size,
    pc_u32 capacity_blocks
);
VOID pc_l2_store_close(PC_L2_STORE *store);
BOOLEAN pc_l2_store_read_block(PC_L2_STORE *store, pc_u64 block_id, PVOID out_buf);
VOID pc_l2_store_put_block(PC_L2_STORE *store, pc_u64 block_id, const void *data);
VOID pc_l2_store_invalidate_range(PC_L2_STORE *store, pc_u64 offset, pc_u64 len);
VOID pc_l2_store_flush_metadata(PC_L2_STORE *store);
VOID pc_l2_store_get_stats(
    PC_L2_STORE *store,
    pc_u32 *attached_out,
    pc_u64 *read_hits_out,
    pc_u64 *demotions_out,
    pc_u64 *valid_blocks_out,
    pc_u64 *capacity_blocks_out
);
VOID pc_l2_store_reset_counters(PC_L2_STORE *store);
#endif
