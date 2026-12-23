#include <assert.h>
#include <stdio.h>
#include "../src/l2_store.h"

int main(void) {
    unsigned char hdr[PC_L2_HEADER_SIZE];
    PC_L2_HEADER parsed;

    /* Standard IEEE CRC32 check vector: "123456789" -> 0xCBF43926 */
    assert(pc_l2_crc32("123456789", 9) == 0xCBF43926u);

    /* Valid clean header roundtrip */
    pc_l2_encode_header(hdr, 4096u, 128u, 1, 17u, 42u, 0x12345678u);
    assert(pc_l2_validate_header(hdr, 4096u, 128u, &parsed) == 1);
    assert(parsed.version == PC_L2_FORMAT_VERSION);
    assert(parsed.block_size == 4096u);
    assert(parsed.capacity_blocks == 128u);
    assert(parsed.clean_shutdown == 1u);
    assert(parsed.entry_count == 17u);
    assert(parsed.generation == 42u);
    assert(parsed.index_crc32 == 0x12345678u);

    /* Wrong geometry rejected */
    assert(pc_l2_validate_header(hdr, 8192u, 128u, NULL) == 0);
    assert(pc_l2_validate_header(hdr, 4096u, 64u, NULL) == 0);

    /* Corrupt byte rejected */
    hdr[15] ^= 0x01u;
    assert(pc_l2_validate_header(hdr, 4096u, 128u, NULL) == 0);

    /* Unclean shutdown rejected */
    pc_l2_encode_header(hdr, 4096u, 128u, 0, 17u, 42u, 0x12345678u);
    assert(pc_l2_validate_header(hdr, 4096u, 128u, NULL) == 0);

    /* entry_count > capacity rejected */
    pc_l2_encode_header(hdr, 4096u, 128u, 1, 129u, 42u, 0x12345678u);
    assert(pc_l2_validate_header(hdr, 4096u, 128u, NULL) == 0);

    /* Index entry roundtrip */
    unsigned char idx_raw[PC_L2_INDEX_ENTRY_SIZE];
    pc_u64 bid = 0;
    pc_u32 slot = 0;
    pc_u64 used = 0;
    pc_l2_encode_index_entry(idx_raw, 0x0123456789ABCDEFULL, 77u, 999999ULL);
    pc_l2_decode_index_entry(idx_raw, &bid, &slot, &used);
    assert(bid == 0x0123456789ABCDEFULL && slot == 77u && used == 999999ULL);

    printf("driver l2_store C unit tests PASSED\n");
    return 0;
}
