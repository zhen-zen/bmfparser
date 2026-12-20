//  SPDX-License-Identifier: GPL-2.0-only
//
//  bmf_codec.cpp
//  bmfparser
//
//  Layer 1 implementation (freestanding C++14; zero STL, zero allocations).

#include "bmfparser/bmf_codec.hpp"

#include <string.h>

static inline uint32_t read_le32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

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
        const int dec = ds_dec(in + info.payload_offset,
                               static_cast<int>(info.payload_size),
                               out,
                               static_cast<int>(info.decompressed_size),
                               0);
        if (dec != static_cast<int>(info.decompressed_size))
            return BmfStatus::DecompressFailed;
    } else {
        memcpy(out, in, info.decompressed_size);
    }

    *out_len = info.decompressed_size;
    return BmfStatus::Ok;
}
