#include "l2_store.h"

#ifdef _KERNEL_MODE
#include <ntddk.h>
#define PC_L2_MEMCPY RtlCopyMemory
#define PC_L2_MEMSET(dst, val, n) RtlFillMemory((dst), (n), (val))
#else
#include <string.h>
#define PC_L2_MEMCPY memcpy
#define PC_L2_MEMSET memset
#endif

pc_u32 pc_l2_crc32(const void *data, size_t len) {
    const unsigned char *bytes = (const unsigned char *)data;
    pc_u32 crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (pc_u32)bytes[i];
        for (int bit = 0; bit < 8; ++bit) {
            if (crc & 1u) {
                crc = (crc >> 1) ^ 0xEDB88320u;
            } else {
                crc >>= 1;
            }
        }
    }
    return ~crc;
}

static void pc_write_u32_le(unsigned char *out, pc_u32 v) {
    out[0] = (unsigned char)(v & 0xFFu);
    out[1] = (unsigned char)((v >> 8) & 0xFFu);
    out[2] = (unsigned char)((v >> 16) & 0xFFu);
    out[3] = (unsigned char)((v >> 24) & 0xFFu);
}

static void pc_write_u64_le(unsigned char *out, pc_u64 v) {
    pc_write_u32_le(out, (pc_u32)(v & 0xFFFFFFFFu));
    pc_write_u32_le(out + 4, (pc_u32)(v >> 32));
}

static pc_u32 pc_read_u32_le(const unsigned char *in) {
    return ((pc_u32)in[0])
        | ((pc_u32)in[1] << 8)
        | ((pc_u32)in[2] << 16)
        | ((pc_u32)in[3] << 24);
}

static pc_u64 pc_read_u64_le(const unsigned char *in) {
    return (pc_u64)pc_read_u32_le(in) | ((pc_u64)pc_read_u32_le(in + 4) << 32);
}

void pc_l2_encode_index_entry(
    unsigned char out[PC_L2_INDEX_ENTRY_SIZE],
    pc_u64 block_id,
    pc_u32 slot,
    pc_u64 last_used
) {
    pc_write_u64_le(out, block_id);
    pc_write_u32_le(out + 8, slot);
    pc_write_u64_le(out + 12, last_used);
}

void pc_l2_decode_index_entry(
    const unsigned char in[PC_L2_INDEX_ENTRY_SIZE],
    pc_u64 *block_id,
    pc_u32 *slot,
    pc_u64 *last_used
) {
    if (block_id != NULL) {
        *block_id = pc_read_u64_le(in);
    }
    if (slot != NULL) {
        *slot = pc_read_u32_le(in + 8);
    }
    if (last_used != NULL) {
        *last_used = pc_read_u64_le(in + 12);
    }
}

void pc_l2_encode_header(
    unsigned char out[PC_L2_HEADER_SIZE],
    pc_u32 block_size,
    pc_u32 capacity_blocks,
    int clean_shutdown,
    pc_u32 entry_count,
    pc_u64 generation,
    pc_u32 index_crc32
) {
    PC_L2_MEMSET(out, 0, PC_L2_HEADER_SIZE);
    PC_L2_MEMCPY(out, PC_L2_MAGIC_BYTES, 8);
    pc_write_u32_le(out + 8, PC_L2_FORMAT_VERSION);
    pc_write_u32_le(out + 12, block_size);
    pc_write_u32_le(out + 16, capacity_blocks);
    out[20] = clean_shutdown ? 1u : 0u;
    pc_write_u32_le(out + 24, entry_count);
    pc_write_u64_le(out + 28, generation);
    pc_write_u32_le(out + 36, index_crc32);
    pc_write_u32_le(out + 40, pc_l2_crc32(out, 40));
}

int pc_l2_validate_header(
    const unsigned char header[PC_L2_HEADER_SIZE],
    pc_u32 expected_block_size,
    pc_u32 expected_capacity_blocks,
    PC_L2_HEADER *parsed_out
) {
    static const unsigned char magic[8] = { 'P', 'C', 'L', '2', 'C', 'A', 'C', 'H' };
    for (size_t i = 0; i < 8; ++i) {
        if (header[i] != magic[i]) {
            return 0;
        }
    }

    pc_u32 version = pc_read_u32_le(header + 8);
    pc_u32 block_size = pc_read_u32_le(header + 12);
    pc_u32 capacity_blocks = pc_read_u32_le(header + 16);
    unsigned char clean_shutdown = header[20];
    pc_u32 entry_count = pc_read_u32_le(header + 24);
    pc_u64 generation = pc_read_u64_le(header + 28);
    pc_u32 index_crc = pc_read_u32_le(header + 36);
    pc_u32 stored_header_crc = pc_read_u32_le(header + 40);

    if (pc_l2_crc32(header, 40) != stored_header_crc) {
        return 0;
    }
    if (version != PC_L2_FORMAT_VERSION
        || block_size != expected_block_size
        || capacity_blocks != expected_capacity_blocks
        || clean_shutdown != 1u
        || entry_count > expected_capacity_blocks) {
        return 0;
    }

    if (parsed_out != NULL) {
        PC_L2_MEMSET(parsed_out, 0, sizeof(*parsed_out));
        PC_L2_MEMCPY(parsed_out->magic, magic, 8);
        parsed_out->version = version;
        parsed_out->block_size = block_size;
        parsed_out->capacity_blocks = capacity_blocks;
        parsed_out->clean_shutdown = clean_shutdown;
        parsed_out->entry_count = entry_count;
        parsed_out->generation = generation;
        parsed_out->index_crc32 = index_crc;
        parsed_out->header_crc32 = stored_header_crc;
    }
    return 1;
}

#ifdef _KERNEL_MODE

#define PC_L2_HASH_EMPTY     0u
#define PC_L2_HASH_TOMBSTONE 0xFFFFFFFFu

static pc_u32 pc_l2_next_pow2(pc_u32 v) {
    pc_u32 p = 1;
    while (p < v && p < 0x80000000u) {
        p <<= 1;
    }
    return p;
}

static pc_u32 pc_l2_hash_block(pc_u64 x) {
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return (pc_u32)(x ^ (x >> 32));
}

static pc_u32 pc_l2_find_slot(const PC_L2_STORE *store, pc_u64 block_id) {
    pc_u32 mask = store->hash_capacity - 1;
    pc_u32 idx = pc_l2_hash_block(block_id) & mask;
    for (pc_u32 step = 0; step < store->hash_capacity; ++step) {
        pc_u32 entry = store->hash_table[idx];
        if (entry == PC_L2_HASH_EMPTY) {
            return PC_L2_HASH_TOMBSTONE;
        }
        if (entry != PC_L2_HASH_TOMBSTONE) {
            pc_u32 slot = entry - 1;
            if (store->slots[slot].valid && store->slots[slot].block_id == block_id) {
                return slot;
            }
        }
        idx = (idx + 1) & mask;
    }
    return PC_L2_HASH_TOMBSTONE;
}

static VOID pc_l2_hash_insert(PC_L2_STORE *store, pc_u64 block_id, pc_u32 slot_idx) {
    pc_u32 mask = store->hash_capacity - 1;
    pc_u32 idx = pc_l2_hash_block(block_id) & mask;
    pc_u32 first_tombstone = PC_L2_HASH_TOMBSTONE;
    for (pc_u32 step = 0; step < store->hash_capacity; ++step) {
        pc_u32 entry = store->hash_table[idx];
        if (entry == PC_L2_HASH_EMPTY) {
            pc_u32 target = (first_tombstone != PC_L2_HASH_TOMBSTONE) ? first_tombstone : idx;
            store->hash_table[target] = slot_idx + 1;
            return;
        }
        if (entry == PC_L2_HASH_TOMBSTONE && first_tombstone == PC_L2_HASH_TOMBSTONE) {
            first_tombstone = idx;
        }
        idx = (idx + 1) & mask;
    }
    if (first_tombstone != PC_L2_HASH_TOMBSTONE) {
        store->hash_table[first_tombstone] = slot_idx + 1;
    }
}

static VOID pc_l2_hash_remove(PC_L2_STORE *store, pc_u64 block_id) {
    pc_u32 mask = store->hash_capacity - 1;
    pc_u32 idx = pc_l2_hash_block(block_id) & mask;
    for (pc_u32 step = 0; step < store->hash_capacity; ++step) {
        pc_u32 entry = store->hash_table[idx];
        if (entry == PC_L2_HASH_EMPTY) {
            return;
        }
        if (entry != PC_L2_HASH_TOMBSTONE) {
            pc_u32 slot = entry - 1;
            if (store->slots[slot].valid && store->slots[slot].block_id == block_id) {
                store->hash_table[idx] = PC_L2_HASH_TOMBSTONE;
                return;
            }
        }
        idx = (idx + 1) & mask;
    }
}

static NTSTATUS pc_l2_read_at(HANDLE h, pc_u64 offset, PVOID buf, ULONG len) {
    IO_STATUS_BLOCK iosb;
    LARGE_INTEGER pos;
    pos.QuadPart = (LONGLONG)offset;
    return ZwReadFile(h, NULL, NULL, NULL, &iosb, buf, len, &pos, NULL);
}

static NTSTATUS pc_l2_write_at(HANDLE h, pc_u64 offset, const void *buf, ULONG len) {
    IO_STATUS_BLOCK iosb;
    LARGE_INTEGER pos;
    pos.QuadPart = (LONGLONG)offset;
    return ZwWriteFile(h, NULL, NULL, NULL, &iosb, (PVOID)buf, len, &pos, NULL);
}

static NTSTATUS pc_l2_set_eof(HANDLE h, pc_u64 size) {
    IO_STATUS_BLOCK iosb;
    FILE_END_OF_FILE_INFORMATION eof;
    eof.EndOfFile.QuadPart = (LONGLONG)size;
    return ZwSetInformationFile(h, &iosb, &eof, sizeof(eof), FileEndOfFileInformation);
}

static VOID pc_l2_mark_unclean_locked(PC_L2_STORE *store) {
    if (!store->dirty_metadata && store->file_handle != NULL) {
        unsigned char header[PC_L2_HEADER_SIZE];
        pc_l2_encode_header(
            header,
            store->block_size,
            store->capacity_blocks,
            0,
            0,
            store->generation,
            0
        );
        (void)pc_l2_write_at(store->file_handle, 0, header, PC_L2_HEADER_SIZE);
        store->dirty_metadata = TRUE;
    }
}

static VOID pc_l2_flush_metadata_locked(PC_L2_STORE *store) {
    if (!store->attached || store->file_handle == NULL) {
        return;
    }

    pc_u64 data_region = (pc_u64)store->capacity_blocks * (pc_u64)store->block_size;
    pc_u64 index_offset = (pc_u64)PC_L2_HEADER_SIZE + data_region;
    ULONG index_bytes = (ULONG)(store->entry_count * PC_L2_INDEX_ENTRY_SIZE);
    unsigned char *index_buf = NULL;
    pc_u32 index_crc = 0;

    if (index_bytes > 0) {
        index_buf = (unsigned char *)ExAllocatePoolWithTag(NonPagedPoolNx, index_bytes, PC_POOL_TAG);
        if (index_buf == NULL) {
            return;
        }
        ULONG pos = 0;
        for (pc_u32 i = 0; i < store->capacity_blocks && pos + PC_L2_INDEX_ENTRY_SIZE <= index_bytes; ++i) {
            if (store->slots[i].valid) {
                pc_l2_encode_index_entry(
                    index_buf + pos,
                    store->slots[i].block_id,
                    i,
                    store->slots[i].last_used
                );
                pos += PC_L2_INDEX_ENTRY_SIZE;
            }
        }
        index_crc = pc_l2_crc32(index_buf, pos);
        (void)pc_l2_write_at(store->file_handle, index_offset, index_buf, pos);
        ExFreePoolWithTag(index_buf, PC_POOL_TAG);
        (void)pc_l2_set_eof(store->file_handle, index_offset + pos);
    } else {
        index_crc = pc_l2_crc32("", 0);
        (void)pc_l2_set_eof(store->file_handle, index_offset);
    }

    store->generation++;
    unsigned char header[PC_L2_HEADER_SIZE];
    pc_l2_encode_header(
        header,
        store->block_size,
        store->capacity_blocks,
        1,
        store->entry_count,
        store->generation,
        index_crc
    );
    (void)pc_l2_write_at(store->file_handle, 0, header, PC_L2_HEADER_SIZE);
    store->dirty_metadata = FALSE;
}

static BOOLEAN pc_l2_try_recover_locked(PC_L2_STORE *store) {
    IO_STATUS_BLOCK iosb;
    FILE_STANDARD_INFORMATION fsi;
    NTSTATUS st = ZwQueryInformationFile(
        store->file_handle,
        &iosb,
        &fsi,
        sizeof(fsi),
        FileStandardInformation
    );
    if (!NT_SUCCESS(st) || fsi.EndOfFile.QuadPart < (LONGLONG)PC_L2_HEADER_SIZE) {
        return FALSE;
    }

    pc_u64 file_len = (pc_u64)fsi.EndOfFile.QuadPart;
    unsigned char header[PC_L2_HEADER_SIZE];
    if (!NT_SUCCESS(pc_l2_read_at(store->file_handle, 0, header, PC_L2_HEADER_SIZE))) {
        return FALSE;
    }

    PC_L2_HEADER parsed;
    if (!pc_l2_validate_header(header, store->block_size, store->capacity_blocks, &parsed)) {
        return FALSE;
    }

    pc_u64 data_region = (pc_u64)store->capacity_blocks * (pc_u64)store->block_size;
    pc_u64 index_offset = (pc_u64)PC_L2_HEADER_SIZE + data_region;
    pc_u64 index_bytes_64 = (pc_u64)parsed.entry_count * (pc_u64)PC_L2_INDEX_ENTRY_SIZE;
    if (file_len < index_offset + index_bytes_64) {
        return FALSE;
    }

    if (parsed.entry_count > 0) {
        ULONG index_bytes = (ULONG)index_bytes_64;
        unsigned char *index_buf = (unsigned char *)ExAllocatePoolWithTag(
            NonPagedPoolNx,
            index_bytes,
            PC_POOL_TAG
        );
        if (index_buf == NULL) {
            return FALSE;
        }
        if (!NT_SUCCESS(pc_l2_read_at(store->file_handle, index_offset, index_buf, index_bytes)) ||
            pc_l2_crc32(index_buf, index_bytes) != parsed.index_crc32) {
            ExFreePoolWithTag(index_buf, PC_POOL_TAG);
            return FALSE;
        }

        pc_u64 max_clock = 0;
        for (pc_u32 i = 0; i < parsed.entry_count; ++i) {
            pc_u64 block_id = 0;
            pc_u32 slot = 0;
            pc_u64 last_used = 0;
            pc_l2_decode_index_entry(
                index_buf + ((SIZE_T)i * PC_L2_INDEX_ENTRY_SIZE),
                &block_id,
                &slot,
                &last_used
            );
            if (slot >= store->capacity_blocks || store->slots[slot].valid) {
                ExFreePoolWithTag(index_buf, PC_POOL_TAG);
                RtlZeroMemory(store->slots, (SIZE_T)store->capacity_blocks * sizeof(PC_L2_SLOT_META));
                RtlZeroMemory(store->hash_table, (SIZE_T)store->hash_capacity * sizeof(pc_u32));
                store->entry_count = 0;
                return FALSE;
            }
            store->slots[slot].block_id = block_id;
            store->slots[slot].last_used = last_used;
            store->slots[slot].valid = 1;
            pc_l2_hash_insert(store, block_id, slot);
            store->entry_count++;
            if (last_used > max_clock) {
                max_clock = last_used;
            }
        }
        ExFreePoolWithTag(index_buf, PC_POOL_TAG);
        store->clock = max_clock;
    }

    store->generation = parsed.generation;
    store->recovered_entries = store->entry_count;
    store->dirty_metadata = FALSE;
    return TRUE;
}

static pc_u32 pc_l2_allocate_slot_locked(PC_L2_STORE *store) {
    for (pc_u32 i = 0; i < store->capacity_blocks; ++i) {
        if (!store->slots[i].valid) {
            return i;
        }
    }
    /* Evict LRU slot in L2. */
    pc_u32 victim = 0;
    pc_u64 min_used = store->slots[0].last_used;
    for (pc_u32 i = 1; i < store->capacity_blocks; ++i) {
        if (store->slots[i].last_used < min_used) {
            min_used = store->slots[i].last_used;
            victim = i;
        }
    }
    pc_l2_hash_remove(store, store->slots[victim].block_id);
    store->slots[victim].valid = 0;
    if (store->entry_count > 0) {
        store->entry_count--;
    }
    return victim;
}

VOID pc_l2_store_init_empty(PC_L2_STORE *store) {
    RtlZeroMemory(store, sizeof(*store));
    KeInitializeMutex(&store->lock, 0);
}

static VOID pc_l2_store_close_locked(PC_L2_STORE *store) {
    if (store->attached && store->file_handle != NULL) {
        pc_l2_flush_metadata_locked(store);
    }
    if (store->file_handle != NULL) {
        ZwClose(store->file_handle);
        store->file_handle = NULL;
    }
    if (store->slots != NULL) {
        ExFreePoolWithTag(store->slots, PC_POOL_TAG);
        store->slots = NULL;
    }
    if (store->hash_table != NULL) {
        ExFreePoolWithTag(store->hash_table, PC_POOL_TAG);
        store->hash_table = NULL;
    }
    store->attached = FALSE;
    store->dirty_metadata = FALSE;
    store->block_size = 0;
    store->capacity_blocks = 0;
    store->entry_count = 0;
    store->hash_capacity = 0;
}

NTSTATUS pc_l2_store_open(
    PC_L2_STORE *store,
    PCUNICODE_STRING nt_path,
    pc_u32 block_size,
    pc_u32 capacity_blocks
) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    if (store == NULL || nt_path == NULL || nt_path->Length == 0 ||
        block_size < 4096u || (block_size & (block_size - 1u)) != 0 ||
        capacity_blocks == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeWaitForSingleObject(&store->lock, Executive, KernelMode, FALSE, NULL);
    pc_l2_store_close_locked(store);

    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(
        &oa,
        (PUNICODE_STRING)nt_path,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
        NULL,
        NULL
    );

    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;
    NTSTATUS st = ZwCreateFile(
        &h,
        GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE,
        &oa,
        &iosb,
        NULL,
        FILE_ATTRIBUTE_NORMAL,
        0,
        FILE_OPEN_IF,
        FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH,
        NULL,
        0
    );
    if (!NT_SUCCESS(st)) {
        KeReleaseMutex(&store->lock, FALSE);
        return st;
    }

    pc_u32 hash_cap = pc_l2_next_pow2(capacity_blocks * 2u);
    PC_L2_SLOT_META *slots = (PC_L2_SLOT_META *)ExAllocatePoolWithTag(
        NonPagedPoolNx,
        (SIZE_T)capacity_blocks * sizeof(PC_L2_SLOT_META),
        PC_POOL_TAG
    );
    pc_u32 *hash_table = (pc_u32 *)ExAllocatePoolWithTag(
        NonPagedPoolNx,
        (SIZE_T)hash_cap * sizeof(pc_u32),
        PC_POOL_TAG
    );
    if (slots == NULL || hash_table == NULL) {
        if (slots != NULL) ExFreePoolWithTag(slots, PC_POOL_TAG);
        if (hash_table != NULL) ExFreePoolWithTag(hash_table, PC_POOL_TAG);
        ZwClose(h);
        KeReleaseMutex(&store->lock, FALSE);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(slots, (SIZE_T)capacity_blocks * sizeof(PC_L2_SLOT_META));
    RtlZeroMemory(hash_table, (SIZE_T)hash_cap * sizeof(pc_u32));

    store->file_handle = h;
    store->block_size = block_size;
    store->capacity_blocks = capacity_blocks;
    store->entry_count = 0;
    store->generation = 1;
    store->clock = 0;
    store->read_hits = 0;
    store->demotions = 0;
    store->recovered_entries = 0;
    store->slots = slots;
    store->hash_table = hash_table;
    store->hash_capacity = hash_cap;
    store->attached = TRUE;

    if (!pc_l2_try_recover_locked(store)) {
        /* Fresh/unclean L2: reset file size and write clean empty header. */
        pc_u64 data_region = (pc_u64)capacity_blocks * (pc_u64)block_size;
        (void)pc_l2_set_eof(store->file_handle, (pc_u64)PC_L2_HEADER_SIZE + data_region);
        unsigned char header[PC_L2_HEADER_SIZE];
        pc_l2_encode_header(header, block_size, capacity_blocks, 1, 0, 1, pc_l2_crc32("", 0));
        (void)pc_l2_write_at(store->file_handle, 0, header, PC_L2_HEADER_SIZE);
        store->dirty_metadata = FALSE;
    }

    KeReleaseMutex(&store->lock, FALSE);
    return STATUS_SUCCESS;
}

VOID pc_l2_store_close(PC_L2_STORE *store) {
    if (store == NULL || KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    KeWaitForSingleObject(&store->lock, Executive, KernelMode, FALSE, NULL);
    pc_l2_store_close_locked(store);
    KeReleaseMutex(&store->lock, FALSE);
}

BOOLEAN pc_l2_store_read_block(PC_L2_STORE *store, pc_u64 block_id, PVOID out_buf) {
    if (store == NULL || out_buf == NULL || KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return FALSE;
    }
    KeWaitForSingleObject(&store->lock, Executive, KernelMode, FALSE, NULL);
    if (!store->attached || store->file_handle == NULL) {
        KeReleaseMutex(&store->lock, FALSE);
        return FALSE;
    }

    pc_u32 slot = pc_l2_find_slot(store, block_id);
    if (slot == PC_L2_HASH_TOMBSTONE) {
        KeReleaseMutex(&store->lock, FALSE);
        return FALSE;
    }

    store->clock++;
    store->slots[slot].last_used = store->clock;
    pc_u64 off = (pc_u64)PC_L2_HEADER_SIZE + ((pc_u64)slot * (pc_u64)store->block_size);
    NTSTATUS st = pc_l2_read_at(store->file_handle, off, out_buf, store->block_size);
    if (NT_SUCCESS(st)) {
        store->read_hits++;
        KeReleaseMutex(&store->lock, FALSE);
        return TRUE;
    }
    KeReleaseMutex(&store->lock, FALSE);
    return FALSE;
}

VOID pc_l2_store_put_block(PC_L2_STORE *store, pc_u64 block_id, const void *data) {
    if (store == NULL || data == NULL || KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    KeWaitForSingleObject(&store->lock, Executive, KernelMode, FALSE, NULL);
    if (!store->attached || store->file_handle == NULL) {
        KeReleaseMutex(&store->lock, FALSE);
        return;
    }

    pc_l2_mark_unclean_locked(store);
    pc_u32 slot = pc_l2_find_slot(store, block_id);
    if (slot == PC_L2_HASH_TOMBSTONE) {
        slot = pc_l2_allocate_slot_locked(store);
        store->slots[slot].block_id = block_id;
        store->slots[slot].valid = 1;
        store->entry_count++;
        pc_l2_hash_insert(store, block_id, slot);
    }

    store->clock++;
    store->slots[slot].last_used = store->clock;
    pc_u64 off = (pc_u64)PC_L2_HEADER_SIZE + ((pc_u64)slot * (pc_u64)store->block_size);
    if (NT_SUCCESS(pc_l2_write_at(store->file_handle, off, data, store->block_size))) {
        store->demotions++;
    }
    KeReleaseMutex(&store->lock, FALSE);
}

VOID pc_l2_store_invalidate_range(PC_L2_STORE *store, pc_u64 offset, pc_u64 len) {
    if (store == NULL || len == 0 || KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    KeWaitForSingleObject(&store->lock, Executive, KernelMode, FALSE, NULL);
    if (!store->attached || store->block_size == 0) {
        KeReleaseMutex(&store->lock, FALSE);
        return;
    }

    pc_u64 bs = (pc_u64)store->block_size;
    pc_u64 first = offset / bs;
    pc_u64 last = (offset + len - 1) / bs;

    for (pc_u64 b = first; b <= last; ++b) {
        pc_u32 slot = pc_l2_find_slot(store, b);
        if (slot != PC_L2_HASH_TOMBSTONE) {
            pc_l2_mark_unclean_locked(store);
            pc_l2_hash_remove(store, b);
            store->slots[slot].valid = 0;
            if (store->entry_count > 0) {
                store->entry_count--;
            }
        }
    }
    KeReleaseMutex(&store->lock, FALSE);
}

VOID pc_l2_store_flush_metadata(PC_L2_STORE *store) {
    if (store == NULL || KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    KeWaitForSingleObject(&store->lock, Executive, KernelMode, FALSE, NULL);
    pc_l2_flush_metadata_locked(store);
    KeReleaseMutex(&store->lock, FALSE);
}

VOID pc_l2_store_get_stats(
    PC_L2_STORE *store,
    pc_u32 *attached_out,
    pc_u64 *read_hits_out,
    pc_u64 *demotions_out,
    pc_u64 *valid_blocks_out,
    pc_u64 *capacity_blocks_out
) {
    if (store == NULL) {
        return;
    }
    if (attached_out != NULL) *attached_out = store->attached ? 1u : 0u;
    if (read_hits_out != NULL) *read_hits_out = store->read_hits;
    if (demotions_out != NULL) *demotions_out = store->demotions;
    if (valid_blocks_out != NULL) *valid_blocks_out = store->entry_count;
    if (capacity_blocks_out != NULL) *capacity_blocks_out = store->capacity_blocks;
}

VOID pc_l2_store_reset_counters(PC_L2_STORE *store) {
    if (store == NULL) {
        return;
    }
    store->read_hits = 0;
    store->demotions = 0;
}

#endif /* _KERNEL_MODE */
