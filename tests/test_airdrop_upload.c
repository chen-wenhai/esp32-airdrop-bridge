#include "airdrop_upload.h"

#include <stdio.h>
#include <string.h>

#include "puff.h"
#include "upload_fixtures.inc"

static int failures;

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) {                                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                          \
            ++failures;                                                                          \
        }                                                                                        \
    } while (0)

// Host inflate adapter: puff is a small public-domain DEFLATE reference
// implementation (tests/third_party/puff.c). Skip the 2-byte zlib header;
// puff ignores the trailing Adler-32 after the final DEFLATE block.
static bool host_inflate(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap,
                         size_t *out_len)
{
    if (!in || !out || !out_len || in_len < 2) {
        return false;
    }
    unsigned long dest_len = (unsigned long)out_cap;
    unsigned long source_len = (unsigned long)(in_len - 2);
    if (puff(out, &dest_len, in + 2, &source_len) != 0) {
        return false;
    }
    *out_len = (size_t)dest_len;
    return true;
}

static void test_dvzip_compressed(void)
{
    uint8_t output[1024];
    size_t output_len = 0;
    CHECK(airdrop_dvzip_decode(fixture_dvzip_compressed, sizeof(fixture_dvzip_compressed),
                               output, sizeof(output), &output_len, host_inflate) ==
          AIRDROP_UPLOAD_OK);
    CHECK(output_len == sizeof(fixture_cpio));
    CHECK(memcmp(output, fixture_cpio, sizeof(fixture_cpio)) == 0);

    output_len = 0;
    CHECK(airdrop_dvzip_decode(fixture_dvzip_two_blocks, sizeof(fixture_dvzip_two_blocks),
                               output, sizeof(output), &output_len, host_inflate) ==
          AIRDROP_UPLOAD_OK);
    CHECK(output_len == sizeof(fixture_cpio));
    CHECK(memcmp(output, fixture_cpio, sizeof(fixture_cpio)) == 0);
}

static void test_dvzip_stored(void)
{
    uint8_t frame[4 + sizeof(fixture_cpio)];
    const uint32_t header = UINT32_C(0x80000000) | (uint32_t)sizeof(fixture_cpio);
    frame[0] = (uint8_t)(header >> 24);
    frame[1] = (uint8_t)(header >> 16);
    frame[2] = (uint8_t)(header >> 8);
    frame[3] = (uint8_t)header;
    memcpy(frame + 4, fixture_cpio, sizeof(fixture_cpio));
    uint8_t output[1024];
    size_t output_len = 0;
    CHECK(airdrop_dvzip_decode(frame, sizeof(frame), output, sizeof(output), &output_len,
                               host_inflate) == AIRDROP_UPLOAD_OK);
    CHECK(output_len == sizeof(fixture_cpio));
    CHECK(memcmp(output, fixture_cpio, sizeof(fixture_cpio)) == 0);

    // Capacity smaller than the stored block must fail, not truncate.
    output_len = 0;
    CHECK(airdrop_dvzip_decode(frame, sizeof(frame), output, sizeof(fixture_cpio) - 1,
                               &output_len, host_inflate) == AIRDROP_UPLOAD_ERR_TOO_LARGE);
}

static void test_dvzip_errors(void)
{
    uint8_t output[1024];
    size_t output_len = 0;
    CHECK(airdrop_dvzip_decode(fixture_dvzip_compressed, 2, output, sizeof(output),
                               &output_len, host_inflate) == AIRDROP_UPLOAD_ERR_TRUNCATED);
    CHECK(airdrop_dvzip_decode(fixture_dvzip_compressed, sizeof(fixture_dvzip_compressed) - 1,
                               output, sizeof(output), &output_len, host_inflate) ==
          AIRDROP_UPLOAD_ERR_TRUNCATED);
    uint8_t corrupt[sizeof(fixture_dvzip_compressed)];
    memcpy(corrupt, fixture_dvzip_compressed, sizeof(corrupt));
    // Deflate payload starts after the 4-byte dvzip header and 2-byte zlib
    // header; BTYPE=11 is a reserved (invalid) block type.
    corrupt[6] = 0x07;
    corrupt[7] = 0xff;
    CHECK(airdrop_dvzip_decode(corrupt, sizeof(corrupt), output, sizeof(output), &output_len,
                               host_inflate) == AIRDROP_UPLOAD_ERR_CORRUPT);
    // Inflate cannot distinguish "output buffer too small" from a corrupt
    // stream, so both map to CORRUPT; stored blocks and CPIO limits report
    // TOO_LARGE explicitly (covered in test_dvzip_stored / test_cpio_extract).
    CHECK(airdrop_dvzip_decode(fixture_dvzip_compressed, sizeof(fixture_dvzip_compressed),
                               output, 8, &output_len, host_inflate) ==
          AIRDROP_UPLOAD_ERR_CORRUPT);
}

static void test_cpio_extract(void)
{
    airdrop_upload_file_t files[AIRDROP_UPLOAD_MAX_FILES];
    size_t count = 0;
    CHECK(airdrop_cpio_extract(fixture_cpio, sizeof(fixture_cpio), files,
                               AIRDROP_UPLOAD_MAX_FILES, &count) == AIRDROP_UPLOAD_OK);
    CHECK(count == 1);
    CHECK(strcmp(files[0].name, "hello.txt") == 0);
    CHECK(files[0].size == 27);
    CHECK(memcmp(files[0].data, "Hello AirDrop from iPhone!\n", 27) == 0);

    // Missing trailer is truncated.
    CHECK(airdrop_cpio_extract(fixture_cpio, sizeof(fixture_cpio) - 12, files,
                               AIRDROP_UPLOAD_MAX_FILES, &count) == AIRDROP_UPLOAD_ERR_TRUNCATED);
    // Corrupt magic.
    uint8_t broken[sizeof(fixture_cpio)];
    memcpy(broken, fixture_cpio, sizeof(fixture_cpio));
    broken[0] = '1';
    CHECK(airdrop_cpio_extract(broken, sizeof(broken), files, AIRDROP_UPLOAD_MAX_FILES,
                               &count) == AIRDROP_UPLOAD_ERR_CORRUPT);
    // File count cap.
    CHECK(airdrop_cpio_extract(fixture_cpio, sizeof(fixture_cpio), files, 0, &count) ==
          AIRDROP_UPLOAD_ERR_TOO_LARGE);
}

static void test_upload_decode(void)
{
    airdrop_upload_file_t files[AIRDROP_UPLOAD_MAX_FILES];
    size_t count = 0;
    uint8_t scratch[1024];
    CHECK(airdrop_upload_decode("application/x-dvzip", fixture_dvzip_compressed,
                                sizeof(fixture_dvzip_compressed), scratch, sizeof(scratch),
                                files, AIRDROP_UPLOAD_MAX_FILES, &count, host_inflate) ==
          AIRDROP_UPLOAD_OK);
    CHECK(count == 1 && strcmp(files[0].name, "hello.txt") == 0 && files[0].size == 27);
    CHECK(memcmp(files[0].data, "Hello AirDrop from iPhone!\n", 27) == 0);

    count = 0;
    CHECK(airdrop_upload_decode("Application/X-DVZIP; charset=binary", fixture_dvzip_compressed,
                                sizeof(fixture_dvzip_compressed), scratch, sizeof(scratch),
                                files, AIRDROP_UPLOAD_MAX_FILES, &count, host_inflate) ==
          AIRDROP_UPLOAD_OK);
    CHECK(count == 1);

    count = 0;
    CHECK(airdrop_upload_decode("application/x-cpio", fixture_cpio, sizeof(fixture_cpio),
                                scratch, sizeof(scratch), files, AIRDROP_UPLOAD_MAX_FILES,
                                &count, host_inflate) == AIRDROP_UPLOAD_OK);
    CHECK(count == 1 && strcmp(files[0].name, "hello.txt") == 0 && files[0].size == 27);

    count = 0;
    CHECK(airdrop_upload_decode("application/octet-stream", fixture_cpio, sizeof(fixture_cpio),
                                scratch, sizeof(scratch), files, AIRDROP_UPLOAD_MAX_FILES,
                                &count, host_inflate) == AIRDROP_UPLOAD_ERR_UNSUPPORTED);
    CHECK(airdrop_upload_decode("application/x-dvzip", fixture_dvzip_compressed,
                                sizeof(fixture_dvzip_compressed), scratch, 8,
                                files, AIRDROP_UPLOAD_MAX_FILES, &count, host_inflate) ==
          AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(strcmp(airdrop_upload_result_name(AIRDROP_UPLOAD_ERR_TRUNCATED), "truncated") == 0);
}

int main(void)
{
    test_dvzip_compressed();
    test_dvzip_stored();
    test_dvzip_errors();
    test_cpio_extract();
    test_upload_decode();
    if (failures != 0) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("airdrop_upload: all checks passed\n");
    return 0;
}
