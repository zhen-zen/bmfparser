//  SPDX-License-Identifier: GPL-2.0-only
//
//  test_codec.cpp
//  bmfparser
//
//  ASan/UBSan unit and real-sample verification tests for Stage 1 (bmf_codec).

#include "bmfparser/bmf_codec.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            ++g_failures;                                                        \
        }                                                                        \
    } while (0)

namespace {

struct BitWriter {
    std::vector<uint8_t> bytes;
    uint64_t buf = 0;
    unsigned bits = 0;

    void push(uint32_t val, unsigned count) {
        buf |= (static_cast<uint64_t>(val) << bits);
        bits += count;
        while (bits >= 8u) {
            bytes.push_back(static_cast<uint8_t>(buf & 0xFFu));
            buf >>= 8u;
            bits -= 8u;
        }
    }

    void flush() {
        if (bits > 0u) {
            bytes.push_back(static_cast<uint8_t>(buf & 0xFFu));
            buf = 0;
            bits = 0;
        }
    }

    void push_header() {
        push(0x5344u, 16u);  // "DS" LE
        push(0x0100u, 16u);  // version 1
    }

    void push_lit(uint8_t b) {
        if (b & 0x80u)
            push(((static_cast<uint32_t>(b & 0x7Fu)) << 2) | 1u, 9u);
        else
            push(((static_cast<uint32_t>(b & 0x7Fu)) << 2) | 2u, 9u);
    }

    void push_offset(uint32_t offset) {
        if (offset < 64u) {
            push((offset << 2) | 0u, 8u);
        } else if (offset < 320u) {
            push(((offset - 64u) << 3) | 3u, 11u);
        } else {
            push(((offset - 320u) << 3) | 7u, 15u);
        }
    }

    void push_len(uint32_t len) {
        // len >= 2
        if (len == 2u) {
            push(1u, 1u);
            return;
        }
        uint32_t k = len - 1u;
        unsigned tz = 0u;
        while ((static_cast<uint32_t>(1u) << (tz + 1u)) <= k)
            ++tz;
        uint32_t extra = k - (static_cast<uint32_t>(1u) << tz);
        // tz zeros, 1-bit, then tz extra bits
        push(0u, tz);
        push(1u, 1u);
        push(extra, tz);
    }

    void push_final_sync() {
        push(0x7FFFu, 15u);
    }
};

}  // namespace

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

    CHECK(bmf_probe(nullptr, 16, &info) == BmfStatus::InvalidArgument);
    CHECK(bmf_probe(hdr, 16, nullptr) == BmfStatus::InvalidArgument);
    CHECK(bmf_decompress_into(hdr, 16, nullptr, 64, &out_len) == BmfStatus::InvalidArgument);
    CHECK(bmf_decompress_into(hdr, 16, out, 64, nullptr) == BmfStatus::InvalidArgument);

    CHECK(bmf_probe(hdr, 0, &info) == BmfStatus::Truncated);
    CHECK(bmf_probe(hdr, 15, &info) == BmfStatus::Truncated);

    write_le32(hdr + 0, 0x12345678u);
    CHECK(bmf_probe(hdr, 16, &info) == BmfStatus::BadMagic);

    write_le32(hdr + 0, BMF_MAGIC);
    write_le32(hdr + 4, 1u);
    write_le32(hdr + 8, 3u);
    write_le32(hdr + 12, 32u);
    CHECK(bmf_probe(hdr, 20, &info) == BmfStatus::InvalidHeader);

    write_le32(hdr + 8, 64u);
    write_le32(hdr + 12, 64u);
    CHECK(bmf_probe(hdr, 16, &info) == BmfStatus::Truncated);
    CHECK(bmf_probe(hdr, 24, &info) == BmfStatus::Truncated);

    write_le32(hdr + 8, 0xFFFFFFF0u);
    write_le32(hdr + 12, 64u);
    CHECK(bmf_probe(hdr, 24, &info) == BmfStatus::Truncated);

    write_le32(hdr + 8, 4u);
    write_le32(hdr + 12, 0u);
    CHECK(bmf_probe(hdr, 20, &info) == BmfStatus::InvalidHeader);

    write_le32(hdr + 8, 4u);
    write_le32(hdr + 12, BMF_DEFAULT_MAX_SIZE + 1u);
    CHECK(bmf_probe(hdr, 20, &info) == BmfStatus::SizeExceeded);

    write_le32(hdr + 8, 4u);
    write_le32(hdr + 12, 128u);
    CHECK(bmf_probe(hdr, 20, &info, 64u) == BmfStatus::SizeExceeded);

    write_le32(hdr + 4, 16u);
    CHECK(bmf_probe(hdr, 24, &info) == BmfStatus::InvalidHeader);

    write_le32(hdr + 4, 32u);
    CHECK(bmf_probe(hdr, 24, &info) == BmfStatus::Truncated);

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

    CHECK(bmf_probe(hdr, 24, &info, 20u) == BmfStatus::SizeExceeded);

    write_le32(hdr + 4, 1u);
    write_le32(hdr + 8, 4u);
    write_le32(hdr + 12, 32u);
    CHECK(bmf_decompress_into(hdr, 20, out, 16, &out_len) == BmfStatus::SizeExceeded);

    hdr[16] = 0xAA;
    hdr[17] = 0xBB;
    hdr[18] = 0xCC;
    hdr[19] = 0xDD;
    CHECK(bmf_decompress_into(hdr, 20, out, 64, &out_len) == BmfStatus::DecompressFailed);
}

static void test_odd_length_ds_tail() {
    const size_t total = BMF_HEADER_SIZE + 5;
    uint8_t *buf = static_cast<uint8_t *>(malloc(total));
    CHECK(buf != nullptr);
    if (!buf) return;

    write_le32(buf + 0, BMF_MAGIC);
    write_le32(buf + 4, 1u);
    write_le32(buf + 8, 5u);
    write_le32(buf + 12, 4u);
    buf[16] = 0x44;
    buf[17] = 0x53;
    buf[18] = 0x01;
    buf[19] = 0x00;
    buf[20] = 0x01;

    uint8_t out[16];
    size_t out_len = 0;
    CHECK(bmf_decompress_into(buf, total, out, sizeof(out), &out_len) == BmfStatus::DecompressFailed);
    free(buf);

    // Direct bmf_ds01_decompress argument checks
    CHECK(bmf_ds01_decompress(nullptr, 8, out, 8) == BmfStatus::InvalidArgument);
    CHECK(bmf_ds01_decompress(out, 8, nullptr, 8) == BmfStatus::InvalidArgument);
    CHECK(bmf_ds01_decompress(out, 8, out, 0) == BmfStatus::InvalidArgument);
    CHECK(bmf_ds01_decompress(out, 3, out, 8) == BmfStatus::DecompressFailed);
}

static void test_ds01_streams() {
    // 1. Valid 7-byte (odd) stream: literal 'A' + final sync
    {
        BitWriter bw;
        bw.push_header();
        bw.push_lit('A');
        bw.push_final_sync();
        bw.flush();
        CHECK(bw.bytes.size() == 7u);

        uint8_t out[4] = {};
        CHECK(bmf_ds01_decompress(bw.bytes.data(), bw.bytes.size(), out, 1u) == BmfStatus::Ok);
        CHECK(out[0] == 'A');
    }

    // 2. Overlapping RLE back-reference (offset=1, len=511) + 0x113F sync at 512 + literal 0xFF
    {
        BitWriter bw;
        bw.push_header();
        bw.push_lit('X');
        bw.push_offset(1u);
        bw.push_len(511u);  // tz=8, extra=254 -> 256+254+1 = 511
        bw.push_offset(0x113Fu);  // valid at out_pos == 512
        bw.push_lit(0xFFu);
        bw.push_final_sync();
        bw.flush();

        uint8_t out[513] = {};
        CHECK(bmf_ds01_decompress(bw.bytes.data(), bw.bytes.size(), out, sizeof(out)) == BmfStatus::Ok);
        for (size_t i = 0; i < 512u; ++i)
            CHECK(out[i] == 'X');
        CHECK(out[512] == 0xFFu);
    }

    // 3. 0x113F sync is valid as final sync (out_len == 1), invalid mid-stream (out_len == 2)
    {
        BitWriter bw;
        bw.push_header();
        bw.push_lit('X');
        bw.push_offset(0x113Fu);
        bw.push_final_sync();
        bw.flush();
        uint8_t out[8] = {};
        CHECK(bmf_ds01_decompress(bw.bytes.data(), bw.bytes.size(), out, 1u) == BmfStatus::Ok);
        CHECK(bmf_ds01_decompress(bw.bytes.data(), bw.bytes.size(), out, 2u) == BmfStatus::DecompressFailed);
    }

    // 4. offset == 0 rejected
    {
        BitWriter bw;
        bw.push_header();
        bw.push_lit('A');
        bw.push_offset(0u);
        bw.push_len(2u);
        bw.push_final_sync();
        bw.flush();
        uint8_t out[8] = {};
        CHECK(bmf_ds01_decompress(bw.bytes.data(), bw.bytes.size(), out, 3u) == BmfStatus::DecompressFailed);
    }

    // 5. offset > out_pos rejected
    {
        BitWriter bw;
        bw.push_header();
        bw.push_lit('A');
        bw.push_offset(2u);
        bw.push_len(2u);
        bw.push_final_sync();
        bw.flush();
        uint8_t out[8] = {};
        CHECK(bmf_ds01_decompress(bw.bytes.data(), bw.bytes.size(), out, 3u) == BmfStatus::DecompressFailed);
    }

    // 6. match_len overflow past out_len rejected
    {
        BitWriter bw;
        bw.push_header();
        bw.push_lit('A');
        bw.push_offset(1u);
        bw.push_len(5u);
        bw.push_final_sync();
        bw.flush();
        uint8_t out[8] = {};
        CHECK(bmf_ds01_decompress(bw.bytes.data(), bw.bytes.size(), out, 4u) == BmfStatus::DecompressFailed);
    }

    // 7. 9 consecutive zero bits in match length rejected
    {
        BitWriter bw;
        bw.push_header();
        bw.push_lit('A');
        bw.push_offset(1u);
        bw.push(0u, 9u);
        bw.push_final_sync();
        bw.flush();
        uint8_t out[16] = {};
        CHECK(bmf_ds01_decompress(bw.bytes.data(), bw.bytes.size(), out, 8u) == BmfStatus::DecompressFailed);
    }

    // 8. Missing/wrong final sync rejected
    {
        BitWriter bw;
        bw.push_header();
        bw.push_lit('A');
        bw.push(0x1234u, 15u);
        bw.flush();
        uint8_t out[4] = {};
        CHECK(bmf_ds01_decompress(bw.bytes.data(), bw.bytes.size(), out, 1u) == BmfStatus::DecompressFailed);
    }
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
    test_ds01_streams();

    if (g_failures != 0) {
        fprintf(stderr, "FAILED: %d check(s)\n", g_failures);
        return 1;
    }
    printf("PASS: all synthetic codec tests passed\n");
    return 0;
}
