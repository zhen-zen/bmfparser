//  SPDX-License-Identifier: GPL-2.0-only
//
//  bmf_codec.cpp
//  bmfparser
//
//  Layer 1 implementation: freestanding C++14 BMF header validation and
//  DS-01 LZ77 decompressor (zero STL, zero allocations, zero OS headers).
//
//  DS-01 bitstream format reference: pali/bmfdec (c7b72f6) and DMSDOS
//  dblspace_dec.c.

#include "bmfparser/bmf_codec.hpp"

#include <string.h>

namespace {

static inline uint32_t read_le32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

// LSB-first 64-bit bitstream reader with explicit byte-wise bounds checks.
struct BitReader {
    const uint8_t *cur;
    const uint8_t *end;
    uint64_t       buf;
    unsigned       bits;

    void refill() {
        while (bits <= 56u && cur < end) {
            buf |= static_cast<uint64_t>(*cur++) << bits;
            bits += 8u;
        }
    }

    bool read(unsigned n, uint32_t *out) {
        if (n > 32u)
            return false;
        if (bits < n)
            refill();
        if (bits < n)
            return false;
        const uint64_t mask = (n == 32u) ? 0xFFFFFFFFull : ((1ull << n) - 1ull);
        *out = static_cast<uint32_t>(buf & mask);
        buf >>= n;
        bits -= n;
        return true;
    }
};

// DS-01 variable-length match count:
//   tz trailing zeros (0..8) followed by a 1-bit, then tz extra bits:
//     tz == 0 -> 2
//     tz in 1..8 -> (1u << tz) + extra + 1u
//   9 consecutive zero bits is invalid.
static bool read_match_len(BitReader &br, size_t *out_len) {
    unsigned tz = 0u;
    while (tz < 9u) {
        uint32_t bit = 0u;
        if (!br.read(1u, &bit))
            return false;
        if (bit != 0u)
            break;
        ++tz;
    }
    if (tz == 9u)
        return false;
    if (tz == 0u) {
        *out_len = 2u;
        return true;
    }
    uint32_t extra = 0u;
    if (!br.read(tz, &extra))
        return false;
    *out_len = (static_cast<size_t>(1u) << tz) + static_cast<size_t>(extra) + 1u;
    return true;
}

}  // namespace

const char *bmf_status_str(BmfStatus status) {
    switch (status) {
        case BmfStatus::Ok:               return "ok";
        case BmfStatus::InvalidArgument:  return "invalid argument";
        case BmfStatus::Truncated:        return "truncated input";
        case BmfStatus::BadMagic:         return "bad FOMB magic";
        case BmfStatus::InvalidHeader:    return "invalid BMF header";
        case BmfStatus::SizeExceeded:     return "size limit exceeded";
        case BmfStatus::DecompressFailed: return "decompression failed";
        case BmfStatus::OutOfMemory:      return "out of memory";
        case BmfStatus::InvalidFormat:    return "invalid BMF format";
        case BmfStatus::InvalidUtf16:     return "invalid UTF-16 string";
        case BmfStatus::InvalidOffset:    return "invalid offset";
    }
    return "unknown status";
}

BmfStatus bmf_ds01_decompress(const uint8_t *in, size_t in_len,
                              uint8_t *out, size_t out_len) {
    if (!in || !out || out_len == 0u)
        return BmfStatus::InvalidArgument;
    if (in_len < 4u)
        return BmfStatus::DecompressFailed;

    BitReader br { in, in + in_len, 0ull, 0u };

    uint32_t magic = 0u;
    uint32_t version = 0u;
    if (!br.read(16u, &magic) || magic != 0x5344u)  // "DS" LE
        return BmfStatus::DecompressFailed;
    if (!br.read(16u, &version))
        return BmfStatus::DecompressFailed;

    size_t out_pos = 0u;
    while (out_pos < out_len) {
        uint32_t tag = 0u;
        if (!br.read(2u, &tag))
            return BmfStatus::DecompressFailed;

        if (tag == 1u) {
            uint32_t lit = 0u;
            if (!br.read(7u, &lit))
                return BmfStatus::DecompressFailed;
            out[out_pos++] = static_cast<uint8_t>(lit | 0x80u);
            continue;
        }
        if (tag == 2u) {
            uint32_t lit = 0u;
            if (!br.read(7u, &lit))
                return BmfStatus::DecompressFailed;
            out[out_pos++] = static_cast<uint8_t>(lit & 0x7Fu);
            continue;
        }

        uint32_t offset = 0u;
        if (tag == 0u) {
            if (!br.read(6u, &offset))
                return BmfStatus::DecompressFailed;
        } else {
            uint32_t wide = 0u;
            if (!br.read(1u, &wide))
                return BmfStatus::DecompressFailed;
            if (wide == 0u) {
                uint32_t raw = 0u;
                if (!br.read(8u, &raw))
                    return BmfStatus::DecompressFailed;
                offset = raw + 64u;
            } else {
                uint32_t raw = 0u;
                if (!br.read(12u, &raw))
                    return BmfStatus::DecompressFailed;
                offset = raw + 320u;
            }
        }

        if (offset == 0u)
            return BmfStatus::DecompressFailed;
        if (offset == 0x113Fu) {
            // Sector sync marker must appear on a 512-byte output boundary.
            if ((out_pos % 512u) != 0u)
                return BmfStatus::DecompressFailed;
            continue;
        }

        size_t match_len = 0u;
        if (!read_match_len(br, &match_len))
            return BmfStatus::DecompressFailed;
        if (offset > out_pos || match_len > out_len - out_pos)
            return BmfStatus::DecompressFailed;

        // Overlapping byte-by-byte LZ77 copy (offset may be smaller than match_len).
        const size_t src_start = out_pos - offset;
        for (size_t i = 0u; i < match_len; ++i)
            out[out_pos + i] = out[src_start + i];
        out_pos += match_len;
    }

    // Final sync token: 3-bit 7 followed by 12-bit (0x113F - 320 = 0x0FFF) => 0x7FFF.
    uint32_t sync = 0u;
    if (!br.read(15u, &sync) || sync != 0x7FFFu)
        return BmfStatus::DecompressFailed;

    return BmfStatus::Ok;
}

BmfStatus bmf_probe(const uint8_t *in, size_t in_len, BmfHeaderInfo *out,
                    uint32_t max_decompressed_size) {
    if (!in || !out)
        return BmfStatus::InvalidArgument;
    if (in_len < BMF_HEADER_SIZE)
        return BmfStatus::Truncated;

    const uint32_t magic = read_le32(in + 0);
    if (magic != BMF_MAGIC)
        return BmfStatus::BadMagic;

    const uint32_t version = read_le32(in + 4);
    if (version == 1u) {
        const uint32_t compressed_size = read_le32(in + 8);
        const uint32_t decompressed_size = read_le32(in + 12);

        if (compressed_size < 4u)
            return BmfStatus::InvalidHeader;
        if (compressed_size > in_len - BMF_HEADER_SIZE)
            return BmfStatus::Truncated;
        if (decompressed_size == 0u)
            return BmfStatus::InvalidHeader;
        if (decompressed_size > max_decompressed_size)
            return BmfStatus::SizeExceeded;
        if (compressed_size > 0x7FFFFFFFu || decompressed_size > 0x7FFFFFFFu)
            return BmfStatus::SizeExceeded;

        out->compressed = true;
        out->payload_offset = BMF_HEADER_SIZE;
        out->payload_size = compressed_size;
        out->decompressed_size = decompressed_size;
        return BmfStatus::Ok;
    }

    // Pre-decompressed FOMB blob: second u32 is first_part_len.
    if (version < 20u)
        return BmfStatus::InvalidHeader;
    if (version > in_len)
        return BmfStatus::Truncated;
    if (in_len > max_decompressed_size)
        return BmfStatus::SizeExceeded;

    out->compressed = false;
    out->payload_offset = 0u;
    out->payload_size = static_cast<uint32_t>(in_len);
    out->decompressed_size = static_cast<uint32_t>(in_len);
    return BmfStatus::Ok;
}

BmfStatus bmf_decompress_into(const uint8_t *in, size_t in_len,
                              uint8_t *out, size_t out_cap, size_t *out_len,
                              uint32_t max_decompressed_size) {
    if (!out || !out_len)
        return BmfStatus::InvalidArgument;

    BmfHeaderInfo info {};
    BmfStatus st = bmf_probe(in, in_len, &info, max_decompressed_size);
    if (st != BmfStatus::Ok)
        return st;

    if (out_cap < info.decompressed_size)
        return BmfStatus::SizeExceeded;

    if (info.compressed) {
        st = bmf_ds01_decompress(in + info.payload_offset,
                                 info.payload_size,
                                 out,
                                 info.decompressed_size);
        if (st != BmfStatus::Ok)
            return st;
    } else {
        memcpy(out, in, info.decompressed_size);
    }

    *out_len = info.decompressed_size;
    return BmfStatus::Ok;
}
