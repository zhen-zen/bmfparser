//  SPDX-License-Identifier: GPL-2.0-only
//
//  bmf_codec.hpp
//  bmfparser
//
//  Layer 1: Allocation-free, freestanding C++14 BMF header validation and
//  DS-01 decompression. Zero STL, exception, RTTI, or OS dependencies.

#ifndef BMFPARSER_BMF_CODEC_HPP
#define BMFPARSER_BMF_CODEC_HPP

#include <stddef.h>
#include <stdint.h>

static constexpr uint32_t BMF_MAGIC = 0x424D4F46u;            // "FOMB" LE
static constexpr uint32_t BMF_HEADER_SIZE = 16u;
static constexpr uint32_t BMF_DEFAULT_MAX_SIZE = 0x400000u;   // 4 MiB

enum class BmfStatus : uint8_t {
    Ok = 0,
    InvalidArgument,
    Truncated,
    BadMagic,
    InvalidHeader,
    SizeExceeded,
    DecompressFailed,
    OutOfMemory,
    InvalidFormat,
    InvalidUtf16,
    InvalidOffset,
};

const char *bmf_status_str(BmfStatus status);

struct BmfHeaderInfo {
    bool     compressed;         // true if version == 1 (DS-01 compressed)
    uint32_t payload_offset;     // 16 if compressed, 0 if pre-decompressed
    uint32_t payload_size;       // compressed payload bytes (or full input if uncompressed)
    uint32_t decompressed_size;  // exact output buffer size required
};

// Decompress a raw DS-01 compressed payload (without the 16-byte FOMB header)
// into a caller-owned output buffer of exact expected length out_len.
BmfStatus bmf_ds01_decompress(const uint8_t *in, size_t in_len,
                              uint8_t *out, size_t out_len);

// Validate a BMF container header (either DS-01 compressed or pre-decompressed).
// Does not allocate or mutate memory.
BmfStatus bmf_probe(const uint8_t *in, size_t in_len, BmfHeaderInfo *out,
                    uint32_t max_decompressed_size = BMF_DEFAULT_MAX_SIZE);

// Validate and decompress (or copy if pre-decompressed) into a caller-owned buffer.
// On success, sets *out_len to the exact number of bytes written.
BmfStatus bmf_decompress_into(const uint8_t *in, size_t in_len,
                              uint8_t *out, size_t out_cap, size_t *out_len,
                              uint32_t max_decompressed_size = BMF_DEFAULT_MAX_SIZE);

#endif  // BMFPARSER_BMF_CODEC_HPP
