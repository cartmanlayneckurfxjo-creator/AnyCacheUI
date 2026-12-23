#include <assert.h>
#include <stdio.h>
#include "../src/defer_write.h"

int main(void) {
    PC_DEFER_CONFIG cfg;
    cfg.policy = PcDeferWrite;
    cfg.defer_latency_ms = 0;
    cfg.dirty_high_watermark_pct = 0;
    cfg.max_flush_batch_blocks = 0;
    pc_defer_normalize_config(&cfg);
    assert(cfg.defer_latency_ms == PC_DEFER_DEFAULT_LATENCY_MS);
    assert(cfg.dirty_high_watermark_pct == PC_DEFER_DEFAULT_WATERMARK);
    assert(cfg.max_flush_batch_blocks == PC_DEFER_DEFAULT_BATCH);

    cfg.defer_latency_ms = 10;
    cfg.dirty_high_watermark_pct = 99;
    cfg.max_flush_batch_blocks = 5000;
    pc_defer_normalize_config(&cfg);
    assert(cfg.defer_latency_ms == PC_DEFER_MIN_LATENCY_MS);
    assert(cfg.dirty_high_watermark_pct == PC_DEFER_DEFAULT_WATERMARK);
    assert(cfg.max_flush_batch_blocks == PC_DEFER_DEFAULT_BATCH);

    cfg.defer_latency_ms = 999999;
    pc_defer_normalize_config(&cfg);
    assert(cfg.defer_latency_ms == PC_DEFER_MAX_LATENCY_MS);

    /* Watermark checks */
    assert(pc_defer_watermark_exceeded(0, 100, 75) == 0);
    assert(pc_defer_watermark_exceeded(74, 100, 75) == 0);
    assert(pc_defer_watermark_exceeded(75, 100, 75) == 1);
    assert(pc_defer_watermark_exceeded(1, 1, 75) == 1);

    /* Due latency checks */
    assert(pc_defer_block_is_due(1000, 1500, 1000) == 0);
    assert(pc_defer_block_is_due(1000, 2000, 1000) == 1);
    assert(pc_defer_block_is_due(2000, 1500, 1000) == 0);

    printf("driver defer_write C unit tests PASSED\n");
    return 0;
}
