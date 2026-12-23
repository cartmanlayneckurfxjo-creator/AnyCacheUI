#pragma once

#include "../include/pc_ioctl.h"

/*
 * M5 Clean-Room Defer-Write (Write-Back) Policy & Safety Helpers.
 * Shared between kernel worker thread (driver.c) and user-mode tests.
 */

#define PC_DEFER_DEFAULT_LATENCY_MS  2000u
#define PC_DEFER_MIN_LATENCY_MS      100u
#define PC_DEFER_MAX_LATENCY_MS      60000u
#define PC_DEFER_DEFAULT_WATERMARK   75u
#define PC_DEFER_DEFAULT_BATCH       64u

typedef enum _PC_WRITE_POLICY {
    PcWriteThrough = 0,
    PcDeferWrite   = 1
} PC_WRITE_POLICY;

typedef struct _PC_DEFER_CONFIG {
    pc_u32 policy;                    /* PC_WRITE_POLICY */
    pc_u32 defer_latency_ms;          /* Age trigger for background flusher */
    pc_u32 dirty_high_watermark_pct;  /* Start draining dirty blocks early */
    pc_u32 max_flush_batch_blocks;    /* Bound single flush burst latency */
} PC_DEFER_CONFIG;

typedef struct _PC_DIRTY_META {
    pc_u64 block_id;
    pc_u64 dirty_since_tick_ms;
    pc_u32 slot_index;
    pc_u32 flush_in_flight;
} PC_DIRTY_META;

/* Normalizes a Defer-Write configuration to safe bounds. */
void pc_defer_normalize_config(PC_DEFER_CONFIG *cfg);

/* Returns 1 if dirty ratio >= high watermark threshold. */
int pc_defer_watermark_exceeded(
    pc_u32 dirty_blocks,
    pc_u32 capacity_blocks,
    pc_u32 watermark_pct
);

/* Returns 1 if a dirty block has reached or exceeded defer_latency_ms. */
int pc_defer_block_is_due(pc_u64 dirty_since_ms, pc_u64 now_ms, pc_u32 latency_ms);

/*
 * Mandatory Kernel M5 Safety Invariants:
 * 1. Never evict a dirty L1 slot before lower-device write completion succeeds.
 * 2. Never pass IRP_MJ_FLUSH_BUFFERS, IRP_MJ_SHUTDOWN, or sleep/hibernate
 *    IRP_MJ_POWER down before all dirty blocks are drained and lower flush finishes.
 * 3. Preserve Read-Your-Own-Writes: reads hitting a dirty block MUST serve the
 *    dirty L1 buffer (never the stale lower volume).
 * 4. Dedicated kernel worker thread (PsCreateSystemThread) performs asynchronous
 *    draining at PASSIVE_LEVEL so dispatch paths never block at DISPATCH_LEVEL.
 */
