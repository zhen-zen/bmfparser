//  SPDX-License-Identifier: GPL-2.0-only
//
//  test_codec.cpp
//  bmfparser
//
//  ASan/UBSan unit and real-sample verification tests for Stage 1 (bmf_codec + bmfdec).

#include "bmfparser/bmf_codec.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            ++g_failures;                                                        \
        }                                                                        \
    } while (0)

static void write_le32(uint8_t *p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

static uint8_t *read_file_exact(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "cannot open '%s': %s\n", path, strerror(errno));
        return nullptr;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return nullptr;
    }
    long sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return nullptr;
    }
    size_t len = static_cast<size_t>(sz);
    // Exact-sized heap allocation so ASan catches even a 1-byte overread.
    uint8_t *buf = static_cast<uint8_t *>(malloc(len > 0 ? len : 1));
    if (!buf) {
        fclose(f);
        return nullptr;
    }
    if (len > 0 && fread(buf, 1, len, f) != len) {
        free(buf);
        fclose(f);
        return nullptr;
    }
    fclose(f);
    *out_len = len;
    return buf;
}

static void test_probe_errors() {
    BmfHeaderInfo info {};
    uint8_t hdr[24];
    memset(hdr, 0, sizeof(hdr));
    uint8_t out[64];
    size_t out_len = 0;

    // Null arguments
    CHECK(bmf_probe(nullptr, 16, &info) == BmfStatus::InvalidArgument);
    CHECK(bmf_probe(hdr, 16, nullptr) == BmfStatus::InvalidArgument);
    CHECK(bmf_decompress_into(hdr, 16, nullptr, 64, &out_len) == BmfStatus::InvalidArgument);
    CHECK(bmf_decompress_into(hdr, 16, out, 64, nullptr) == BmfStatus::InvalidArgument);

    // Too short
    CHECK(bmf_probe(hdr, 0, &info) == BmfStatus::Truncated);
    CHECK(bmf_probe(hdr, 15, &info) == BmfStatus::Truncated);

    // Bad magic
    write_le32(hdr + 0, 0x12345678u);
    CHECK(bmf_probe(hdr, 16, &info) == BmfStatus::BadMagic);

    // Compressed: compressed_size < 4
    write_le32(hdr + 0, BMF_MAGIC);
    write_le32(hdr + 4, 1u);
    write_le32(hdr + 8, 3u);
    write_le32(hdr + 12, 32u);
    CHECK(bmf_probe(hdr, 20, &info) == BmfStatus::InvalidHeader);

    // Compressed: compressed_size > in_len - 16 (regression from bmf_refactor)
    write_le32(hdr + 8, 64u);
    write_le32(hdr + 12, 64u);
    CHECK(bmf_probe(hdr, 16, &info) == BmfStatus::Truncated);
    CHECK(bmf_probe(hdr, 24, &info) == BmfStatus::Truncated);

    // Compressed: uint32_t overflow attempt
    write_le32(hdr + 8, 0xFFFFFFF0u);
    write_le32(hdr + 12, 64u);
    CHECK(bmf_probe(hdr, 24, &info) == BmfStatus::Truncated);

    // Compressed: decompressed_size == 0
    write_le32(hdr + 8, 4u);
    write_le32(hdr + 12, 0u);
    CHECK(bmf_probe(hdr, 20, &info) == BmfStatus::InvalidHeader);

    // Compressed: decompressed_size > max
    write_le32(hdr + 8, 4u);
    write_le32(hdr + 12, BMF_DEFAULT_MAX_SIZE + 1u);
    CHECK(bmf_probe(hdr, 20, &info) == BmfStatus::SizeExceeded);

    // Compressed: custom max limit
    write_le32(hdr + 8, 4u);
    write_le32(hdr + 12, 128u);
    CHECK(bmf_probe(hdr, 20, &info, 64u) == BmfStatus::SizeExceeded);

    // Pre-decompressed: version (first_part_len) < 20
    write_le32(hdr + 4, 16u);
    CHECK(bmf_probe(hdr, 24, &info) == BmfStatus::InvalidHeader);

    // Pre-decompressed: version > in_len
    write_le32(hdr + 4, 32u);
    CHECK(bmf_probe(hdr, 24, &info) == BmfStatus::Truncated);

    // Pre-decompressed: valid passthrough
    write_le32(hdr + 4, 24u);
    CHECK(bmf_probe(hdr, 24, &info) == BmfStatus::Ok);
    CHECK(!info.compressed);
    CHECK(info.payload_offset == 0u);
    CHECK(info.payload_size == 24u);
    CHECK(info.decompressed_size == 24u);
    CHECK(bmf_decompress_into(hdr, 24, out, 23, &out_len) == BmfStatus::SizeExceeded);
    CHECK(bmf_decompress_into(hdr, 24, out, 24, &out_len) == BmfStatus::Ok);
    CHECK(out_len == 24u);
    CHECK(memcmp(out, hdr, 24) == 0);

    // Pre-decompressed: exceeds max_decompressed_size
    CHECK(bmf_probe(hdr, 24, &info, 20u) == BmfStatus::SizeExceeded);

    // Compressed: out_cap too small
    write_le32(hdr + 4, 1u);
    write_le32(hdr + 8, 4u);
    write_le32(hdr + 12, 32u);
    CHECK(bmf_decompress_into(hdr, 20, out, 16, &out_len) == BmfStatus::SizeExceeded);

    // Compressed: bad DS magic
    hdr[16] = 0xAA;
    hdr[17] = 0xBB;
    hdr[18] = 0xCC;
    hdr[19] = 0xDD;
    CHECK(bmf_decompress_into(hdr, 20, out, 64, &out_len) == BmfStatus::DecompressFailed);
}

static void test_odd_length_ds_tail() {
    // Exact-sized odd-length (5 bytes) compressed payload with DS header + 1 trailing byte.
    // Under the old __u16* ((lin+1)>>1) reader, ASan flags a 1-byte heap-buffer-overflow.
    const size_t total = BMF_HEADER_SIZE + 5;
    uint8_t *buf = static_cast<uint8_t *>(malloc(total));
    CHECK(buf != nullptr);
    if (!buf) return;

    write_le32(buf + 0, BMF_MAGIC);
    write_le32(buf + 4, 1u);
    write_le32(buf + 8, 5u);
    write_le32(buf + 12, 4u);
    // DS magic (0x5344 LE), version 0x0001, then one trailing byte (0x01)
    buf[16] = 0x44;
    buf[17] = 0x53;
    buf[18] = 0x01;
    buf[19] = 0x00;
    buf[20] = 0x01;

    uint8_t out[16];
    size_t out_len = 0;
    BmfStatus st = bmf_decompress_into(buf, total, out, sizeof(out), &out_len);
    CHECK(st == BmfStatus::DecompressFailed);
    free(buf);

    // Direct ds_dec boundary checks
    CHECK(ds_dec(nullptr, 8, out, 8, 0) < 0);
    CHECK(ds_dec(out, 8, nullptr, 8, 0) < 0);
    CHECK(ds_dec(out, 3, out, 8, 0) < 0);
    CHECK(ds_dec(out, 8, out, 0, 0) < 0);
}

static void test_valid_synthetic_ds_odd_and_even() {
    // Build a minimal valid DS-01 stream emitting 1 literal byte (0x41 'A')
    // followed by the final sync token 0x113f.
    // Bit layout (LSB-first):
    //   16 bits: 0x5344 ("DS" magic)
    //   16 bits: 0x0100 (version 1 after byte swap)
    //    9 bits: literal 'A' (0x41): tag=2 (0b10), val=(0x41 << 2) | 2 = 0x106
    //   15 bits: sync 0x113f: 3-bit 7 (0b111), 12-bit (0x113f - 320 = 0x0FFF)
    // Total payload bits: 32 + 9 + 15 = 56 bits = 7 bytes (ODD length!)
    uint8_t payload[7] = {};
    uint64_t bits = 0;
    int nbits = 0;
    auto push = [&](uint32_t val, int count) {
        bits |= (static_cast<uint64_t>(val) << nbits);
        nbits += count;
    };
    push(0x5344u, 16);
    push(0x0100u, 16);
    push((static_cast<uint32_t>('A') << 2) | 2u, 9);
    push(7u, 3);
    push(0x113fu - 320u, 12);
    CHECK(nbits == 56);
    for (int i = 0; i < 7; ++i)
        payload[i] = static_cast<uint8_t>((bits >> (i * 8)) & 0xFFu);

    const size_t total = BMF_HEADER_SIZE + sizeof(payload);
    uint8_t *buf = static_cast<uint8_t *>(malloc(total));
    CHECK(buf != nullptr);
    if (!buf) return;
    write_le32(buf + 0, BMF_MAGIC);
    write_le32(buf + 4, 1u);
    write_le32(buf + 8, static_cast<uint32_t>(sizeof(payload)));
    write_le32(buf + 12, 1u);
    memcpy(buf + BMF_HEADER_SIZE, payload, sizeof(payload));

    uint8_t out[4];
    size_t out_len = 0;
    BmfStatus st = bmf_decompress_into(buf, total, out, sizeof(out), &out_len);
    CHECK(st == BmfStatus::Ok);
    CHECK(out_len == 1u);
    CHECK(out[0] == 'A');
    free(buf);
}

static int verify_pair(const char *bmf_path, const char *bin_path) {
    size_t bmf_len = 0;
    size_t bin_len = 0;
    uint8_t *bmf = read_file_exact(bmf_path, &bmf_len);
    uint8_t *expected = read_file_exact(bin_path, &bin_len);
    if (!bmf || !expected) {
        free(bmf);
        free(expected);
        return 1;
    }

    BmfHeaderInfo info {};
    BmfStatus st = bmf_probe(bmf, bmf_len, &info);
    if (st != BmfStatus::Ok) {
        fprintf(stderr, "FAIL probe %s: %s\n", bmf_path, bmf_status_str(st));
        free(bmf);
        free(expected);
        return 1;
    }

    uint8_t *out = static_cast<uint8_t *>(malloc(info.decompressed_size));
    size_t out_len = 0;
    st = bmf_decompress_into(bmf, bmf_len, out, info.decompressed_size, &out_len);
    if (st != BmfStatus::Ok || out_len != bin_len || memcmp(out, expected, bin_len) != 0) {
        fprintf(stderr, "FAIL decompress %s: status=%s out_len=%zu expected=%zu\n",
                bmf_path, bmf_status_str(st), out_len, bin_len);
        free(out);
        free(bmf);
        free(expected);
        return 1;
    }

    // Also verify pre-decompressed passthrough on the .bin output itself.
    BmfHeaderInfo raw_info {};
    st = bmf_probe(expected, bin_len, &raw_info);
    if (st != BmfStatus::Ok || raw_info.compressed || raw_info.decompressed_size != bin_len) {
        fprintf(stderr, "FAIL raw probe %s: %s\n", bin_path, bmf_status_str(st));
        free(out);
        free(bmf);
        free(expected);
        return 1;
    }
    size_t raw_out_len = 0;
    st = bmf_decompress_into(expected, bin_len, out, bin_len, &raw_out_len);
    if (st != BmfStatus::Ok || raw_out_len != bin_len || memcmp(out, expected, bin_len) != 0) {
        fprintf(stderr, "FAIL raw passthrough %s: %s\n", bin_path, bmf_status_str(st));
        free(out);
        free(bmf);
        free(expected);
        return 1;
    }

    printf("OK %s: compressed=%u (%s) -> %zu bytes\n",
           bmf_path, info.payload_size, (info.payload_size & 1u) ? "odd" : "even", out_len);

    free(out);
    free(bmf);
    free(expected);
    return 0;
}

int main(int argc, char *argv[]) {
    if (argc == 4 && strcmp(argv[1], "--verify-pair") == 0)
        return verify_pair(argv[2], argv[3]);

    if (argc != 1) {
        fprintf(stderr, "Usage:\n  %s\n  %s --verify-pair <file.bmf> <expected.bin>\n",
                argv[0], argv[0]);
        return 1;
    }

    test_probe_errors();
    test_odd_length_ds_tail();
    test_valid_synthetic_ds_odd_and_even();

    if (g_failures != 0) {
        fprintf(stderr, "FAILED: %d check(s)\n", g_failures);
        return 1;
    }
    printf("PASS: all synthetic codec tests passed\n");
    return 0;
}
