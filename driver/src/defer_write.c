#include "defer_write.h"

void pc_defer_normalize_config(PC_DEFER_CONFIG *cfg) {
    if (cfg == NULL) {
        return;
    }
    if (cfg->defer_latency_ms == 0u) {
        cfg->defer_latency_ms = PC_DEFER_DEFAULT_LATENCY_MS;
    } else if (cfg->defer_latency_ms < PC_DEFER_MIN_LATENCY_MS) {
        cfg->defer_latency_ms = PC_DEFER_MIN_LATENCY_MS;
    } else if (cfg->defer_latency_ms > PC_DEFER_MAX_LATENCY_MS) {
        cfg->defer_latency_ms = PC_DEFER_MAX_LATENCY_MS;
    }

    if (cfg->dirty_high_watermark_pct == 0u || cfg->dirty_high_watermark_pct > 95u) {
        cfg->dirty_high_watermark_pct = PC_DEFER_DEFAULT_WATERMARK;
    }
    if (cfg->max_flush_batch_blocks == 0u || cfg->max_flush_batch_blocks > 1024u) {
        cfg->max_flush_batch_blocks = PC_DEFER_DEFAULT_BATCH;
    }
}

int pc_defer_watermark_exceeded(
    pc_u32 dirty_blocks,
    pc_u32 capacity_blocks,
    pc_u32 watermark_pct
) {
    if (capacity_blocks == 0u || dirty_blocks == 0u) {
        return 0;
    }
    if (watermark_pct == 0u || watermark_pct > 100u) {
        watermark_pct = PC_DEFER_DEFAULT_WATERMARK;
    }
    pc_u64 threshold = ((pc_u64)capacity_blocks * (pc_u64)watermark_pct) / 100ULL;
    if (threshold == 0ULL) {
        threshold = 1ULL;
    }
    return ((pc_u64)dirty_blocks >= threshold) ? 1 : 0;
}

int pc_defer_block_is_due(pc_u64 dirty_since_ms, pc_u64 now_ms, pc_u32 latency_ms) {
    if (now_ms < dirty_since_ms) {
        return 0;
    }
    return ((now_ms - dirty_since_ms) >= (pc_u64)latency_ms) ? 1 : 0;
}
