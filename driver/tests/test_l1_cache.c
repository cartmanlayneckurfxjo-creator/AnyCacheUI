#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/l1_cache.h"

int main(void) {
    PC_L1_CACHE cache;
    PC_CACHE_STATS stats;
    unsigned char block[4096];
    unsigned char victim[4096];
    unsigned char out[4096];
    pc_u64 victim_id = 0;
    pc_u32 write_seq = 0;
    int had_eviction = 0;

    assert(pc_l1_init(&cache, 4096, 4) == 0);

    /* Miss on empty cache */
    assert(pc_l1_lookup_copy(&cache, 10, 0, out, 4096) == 0);

    /* Insert and hit */
    memset(block, 0xAA, sizeof(block));
    pc_l1_insert(&cache, 10, block);
    assert(pc_l1_lookup_copy(&cache, 10, 0, out, 4096) == 1);
    assert(out[0] == 0xAA && out[4095] == 0xAA);

    /* Partial-block read hit */
    memset(out, 0, sizeof(out));
    assert(pc_l1_lookup_copy(&cache, 10, 128, out, 16) == 1);
    assert(out[0] == 0xAA && out[15] == 0xAA);

    /* Fill remaining slots and trigger Clock eviction with L2 victim export */
    for (pc_u64 i = 1; i <= 4; ++i) {
        memset(block, (int)(0x10 + i), sizeof(block));
        assert(pc_l1_insert_ex(&cache, 10 + i, block, 0, 0, &victim_id, victim, &had_eviction) == 0);
    }
    assert(had_eviction == 1);
    assert(victim_id == 10 && victim[0] == 0xAA);
    pc_l1_get_stats(&cache, &stats);
    assert(stats.evictions == 1);
    assert(stats.valid_blocks == 4);

    /* Write invalidation covering blocks 11 and 12 */
    pc_l1_invalidate_range(&cache, 11 * 4096 + 100, 4096, 0);
    assert(pc_l1_lookup_copy(&cache, 11, 0, out, 4096) == 0);
    assert(pc_l1_lookup_copy(&cache, 12, 0, out, 4096) == 0);

    /* TRIM invalidation */
    pc_l1_invalidate_range(&cache, 13 * 4096, 4096, 1);
    assert(pc_l1_lookup_copy(&cache, 13, 0, out, 4096) == 0);

    /* Full clean flush */
    pc_l1_flush_all(&cache);
    pc_l1_get_stats(&cache, &stats);
    assert(stats.valid_blocks == 0);
    assert(stats.write_invalidations == 2);
    assert(stats.trim_invalidations == 1);

    /* M5 Defer-Write dirty safety: never evict dirty slots */
    for (pc_u64 i = 0; i < 4; ++i) {
        memset(block, (int)(0x40 + i), sizeof(block));
        assert(pc_l1_insert_ex(&cache, 20 + i, block, 1, 100 + i * 50, NULL, NULL, NULL) == 0);
    }
    assert(pc_l1_dirty_count(&cache) == 4);
    /* Inserting 5th block MUST fail (-1) because all 4 slots are dirty */
    memset(block, 0x99, sizeof(block));
    assert(pc_l1_insert_ex(&cache, 99, block, 1, 500, NULL, NULL, NULL) == -1);

    /* Overwrite still-dirty (not in flight) block 21 -> counts as coalesced TBW write */
    memset(block, 0x55, sizeof(block));
    assert(pc_l1_insert_ex(&cache, 21, block, 1, 160, NULL, NULL, NULL) == 0);
    assert(pc_l1_dirty_count(&cache) == 4);

    /* Not due yet at t=200 with latency=500 */
    assert(pc_l1_claim_due_dirty(&cache, 200, 500, 0, &victim_id, &write_seq, out) == 0);

    /* Due at t=600 -> claims lowest due block_id (20) */
    assert(pc_l1_claim_due_dirty(&cache, 600, 500, 0, &victim_id, &write_seq, out) == 1);
    assert(victim_id == 20 && out[0] == 0x40);

    /* Simulate newer write arriving while block 20 is in flight */
    memset(block, 0x77, sizeof(block));
    assert(pc_l1_update_existing(&cache, 20, 0, block, 4, 1, 610) == 1);

    /* Completing stale write_seq MUST NOT clear dirty! */
    pc_l1_complete_dirty_flush(&cache, 20, write_seq, 1);
    assert(pc_l1_dirty_count(&cache) == 4);

    /* Re-claim with force_all and complete with current write_seq -> clears dirty */
    assert(pc_l1_claim_due_dirty(&cache, 620, 500, 1, &victim_id, &write_seq, out) == 1);
    assert(victim_id == 20 && out[0] == 0x77);
    pc_l1_complete_dirty_flush(&cache, 20, write_seq, 1);
    assert(pc_l1_dirty_count(&cache) == 3);

    pc_l1_get_stats(&cache, &stats);
    assert(stats.deferred_flushes == 1);
    assert(stats.coalesced_write_blocks == 1);

    /* Clean flush preserves the 3 remaining dirty blocks */
    pc_l1_flush_all(&cache);
    assert(pc_l1_dirty_count(&cache) == 3);

    pc_l1_destroy(&cache);
    printf("driver l1_cache C unit tests (incl. M4/M5) PASSED\n");
    return 0;
}
