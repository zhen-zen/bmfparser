//  SPDX-License-Identifier: GPL-2.0-only
//
//  bmf_core.cpp
//  bmfparser
//
//  Layer 2 implementation: strictly freestanding C++14 BMF parser.
//  Zero STL, zero exceptions, zero RTTI, zero OS/IOKit headers.

#include "bmfparser/bmf_core.hpp"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Arena allocator
// ---------------------------------------------------------------------------

struct BmfArenaChunk {
    BmfArenaChunk *next;
    size_t         alloc_size;
    size_t         cap;
    size_t         used;
};

static inline size_t align_up(size_t val, size_t align, bool *ok) {
    const size_t mask = align - 1u;
    if (val > SIZE_MAX - mask) {
        *ok = false;
        return 0u;
    }
    *ok = true;
    return (val + mask) & ~mask;
}

static inline size_t arena_header_size() {
    bool ok = true;
    return align_up(sizeof(BmfArenaChunk), 8u, &ok);
}

void bmf_arena_init(BmfArena *arena, BmfAllocator allocator,
                    size_t max_bytes, size_t chunk_size) {
    memset(arena, 0, sizeof(*arena));
    arena->allocator = allocator;
    arena->max_bytes = max_bytes;
    arena->chunk_size = chunk_size > 256u ? chunk_size : 256u;
}

void *bmf_arena_alloc(BmfArena *arena, size_t bytes, size_t align) {
    if (!arena || !arena->allocator.alloc)
        return nullptr;
    if (bytes == 0u)
        return nullptr;
    if (align == 0u || (align & (align - 1u)) != 0u)
        return nullptr;

    const size_t hdr_size = arena_header_size();

    // Try current chunk first.
    if (arena->head) {
        BmfArenaChunk *c = arena->head;
        const size_t base_addr = reinterpret_cast<uintptr_t>(c) + hdr_size;
        const size_t cur_addr = base_addr + c->used;
        const size_t pad = (align - (cur_addr & (align - 1u))) & (align - 1u);
        if (pad <= c->cap - c->used && bytes <= c->cap - c->used - pad) {
            uint8_t *ptr = reinterpret_cast<uint8_t *>(c) + hdr_size + c->used + pad;
            c->used += pad + bytes;
            memset(ptr, 0, bytes);
            return ptr;
        }
    }

    // Need a new chunk. Include alignment padding so returned pointer satisfies align.
    // Subtract hdr_size so normal allocations fit within exact chunk_size (e.g., 4096 B page/zone).
    const size_t extra_align = (align > 8u) ? align : 0u;
    if (bytes > SIZE_MAX - extra_align)
        return nullptr;
    const size_t needed_payload = bytes + extra_align;
    const size_t default_payload = (arena->chunk_size > hdr_size)
                                       ? (arena->chunk_size - hdr_size)
                                       : 256u;
    const size_t payload_cap = (needed_payload > default_payload)
                                   ? needed_payload
                                   : default_payload;
    if (payload_cap > SIZE_MAX - hdr_size)
        return nullptr;
    const size_t total = hdr_size + payload_cap;
    if (total > arena->max_bytes || arena->total_bytes > arena->max_bytes - total)
        return nullptr;

    BmfArenaChunk *chunk = static_cast<BmfArenaChunk *>(
        arena->allocator.alloc(total, arena->allocator.ctx));
    if (!chunk)
        return nullptr;

    chunk->next = arena->head;
    chunk->alloc_size = total;
    chunk->cap = payload_cap;
    chunk->used = 0u;
    arena->head = chunk;
    arena->total_bytes += total;

    const size_t base_addr = reinterpret_cast<uintptr_t>(chunk) + hdr_size;
    const size_t pad = (align - (base_addr & (align - 1u))) & (align - 1u);
    if (pad > chunk->cap || bytes > chunk->cap - pad)
        return nullptr;
    uint8_t *ptr = reinterpret_cast<uint8_t *>(chunk) + hdr_size + pad;
    chunk->used = pad + bytes;
    memset(ptr, 0, bytes);
    return ptr;
}

void *bmf_arena_calloc(BmfArena *arena, size_t count, size_t elem_size,
                       size_t align) {
    if (count == 0u || elem_size == 0u)
        return nullptr;
    if (count > SIZE_MAX / elem_size)
        return nullptr;
    return bmf_arena_alloc(arena, count * elem_size, align);
}

void bmf_arena_destroy(BmfArena *arena) {
    if (!arena)
        return;
    BmfArenaChunk *c = arena->head;
    while (c) {
        BmfArenaChunk *next = c->next;
        const size_t sz = c->alloc_size;
        if (arena->allocator.free)
            arena->allocator.free(c, sz, arena->allocator.ctx);
        c = next;
    }
    arena->head = nullptr;
    arena->total_bytes = 0u;
}

// ---------------------------------------------------------------------------
// ASCII case-insensitive, type-name, and GUID helpers
// ---------------------------------------------------------------------------

static inline char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

static inline bool is_hex_digit(char c) {
    return (c >= '0' && c <= '9') ||
           (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
}

bool bmf_ieq(const char *a, const char *b) {
    if (!a || !b)
        return false;
    while (*a && *b) {
        if (ascii_lower(*a) != ascii_lower(*b))
            return false;
        ++a;
        ++b;
    }
    return *a == *b;
}

bool bmf_iprefix(const char *s, const char *prefix) {
    if (!s || !prefix)
        return false;
    while (*prefix) {
        if (ascii_lower(*s) != ascii_lower(*prefix))
            return false;
        ++s;
        ++prefix;
    }
    return true;
}

const char *bmf_data_type_name(BmfDataType type) {
    switch (type) {
        case BmfDataType::Sint16:   return "sint16";
        case BmfDataType::Sint32:   return "sint32";
        case BmfDataType::Real32:   return "real32";
        case BmfDataType::Real64:   return "real64";
        case BmfDataType::String:   return "string";
        case BmfDataType::Boolean:  return "boolean";
        case BmfDataType::Object:   return "object";
        case BmfDataType::Sint8:    return "sint8";
        case BmfDataType::Uint8:    return "uint8";
        case BmfDataType::Uint16:   return "uint16";
        case BmfDataType::Uint32:   return "uint32";
        case BmfDataType::Sint64:   return "sint64";
        case BmfDataType::Uint64:   return "uint64";
        case BmfDataType::Datetime: return "datetime";
        case BmfDataType::Char16:   return "char16";
        case BmfDataType::Unknown:  break;
    }
    return "unknown";
}

static bool is_known_data_type(uint8_t raw) {
    switch (static_cast<BmfDataType>(raw)) {
        case BmfDataType::Sint16:
        case BmfDataType::Sint32:
        case BmfDataType::Real32:
        case BmfDataType::Real64:
        case BmfDataType::String:
        case BmfDataType::Boolean:
        case BmfDataType::Object:
        case BmfDataType::Sint8:
        case BmfDataType::Uint8:
        case BmfDataType::Uint16:
        case BmfDataType::Uint32:
        case BmfDataType::Sint64:
        case BmfDataType::Uint64:
        case BmfDataType::Datetime:
        case BmfDataType::Char16:
            return true;
        case BmfDataType::Unknown:
            break;
    }
    return false;
}

static bool data_type_from_cimtype(const char *s, BmfDataType *out) {
    if (bmf_ieq(s, "string"))   { *out = BmfDataType::String;   return true; }
    if (bmf_ieq(s, "real64"))   { *out = BmfDataType::Real64;   return true; }
    if (bmf_ieq(s, "real32"))   { *out = BmfDataType::Real32;   return true; }
    if (bmf_ieq(s, "sint32"))   { *out = BmfDataType::Sint32;   return true; }
    if (bmf_ieq(s, "uint32"))   { *out = BmfDataType::Uint32;   return true; }
    if (bmf_ieq(s, "sint16"))   { *out = BmfDataType::Sint16;   return true; }
    if (bmf_ieq(s, "uint16"))   { *out = BmfDataType::Uint16;   return true; }
    if (bmf_ieq(s, "sint64"))   { *out = BmfDataType::Sint64;   return true; }
    if (bmf_ieq(s, "uint64"))   { *out = BmfDataType::Uint64;   return true; }
    if (bmf_ieq(s, "sint8"))    { *out = BmfDataType::Sint8;    return true; }
    if (bmf_ieq(s, "uint8"))    { *out = BmfDataType::Uint8;    return true; }
    if (bmf_ieq(s, "datetime")) { *out = BmfDataType::Datetime; return true; }
    if (bmf_ieq(s, "char16"))   { *out = BmfDataType::Char16;   return true; }
    if (bmf_ieq(s, "boolean"))  { *out = BmfDataType::Boolean;  return true; }
    return false;
}

bool bmf_normalize_guid(BmfString raw, BmfArena *arena, BmfString *out) {
    if (!raw.ptr || !arena || !out)
        return false;

    const char *p = raw.ptr;
    uint32_t len = raw.len;
    if (len == 38u) {
        if (p[0] != '{' || p[37] != '}')
            return false;
        ++p;
        len = 36u;
    } else if (len != 36u) {
        return false;
    }

    for (uint32_t i = 0u; i < 36u; ++i) {
        if (i == 8u || i == 13u || i == 18u || i == 23u) {
            if (p[i] != '-')
                return false;
        } else {
            if (!is_hex_digit(p[i]))
                return false;
        }
    }

    char *dst = static_cast<char *>(bmf_arena_alloc(arena, 37u, 1u));
    if (!dst)
        return false;
    for (uint32_t i = 0u; i < 36u; ++i)
        dst[i] = ascii_lower(p[i]);
    dst[36] = '\0';
    out->ptr = dst;
    out->len = 36u;
    return true;
}

// ---------------------------------------------------------------------------
// Bounds-checked cursor
// ---------------------------------------------------------------------------

struct BmfCursor {
    const uint8_t *base;
    uint32_t       abs_offset;
    uint32_t       len;
    uint32_t       pos;

    uint32_t remaining() const { return len - pos; }
    uint32_t cur_abs_offset() const { return abs_offset + pos; }

    bool peek_u32_at(uint32_t rel_off, uint32_t *out) const {
        if (rel_off > len || len - rel_off < 4u)
            return false;
        const uint8_t *p = base + rel_off;
        *out = static_cast<uint32_t>(p[0]) |
               (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
        return true;
    }

    bool peek_u16_at(uint32_t rel_off, uint16_t *out) const {
        if (rel_off > len || len - rel_off < 2u)
            return false;
        const uint8_t *p = base + rel_off;
        *out = static_cast<uint16_t>(static_cast<uint16_t>(p[0]) |
                                     (static_cast<uint16_t>(p[1]) << 8));
        return true;
    }

    bool read_u32(uint32_t *out) {
        if (!peek_u32_at(pos, out))
            return false;
        pos += 4u;
        return true;
    }

    bool read_i32(int32_t *out) {
        uint32_t u = 0u;
        if (!read_u32(&u))
            return false;
        memcpy(out, &u, sizeof(u));
        return true;
    }

    bool subslice(uint32_t rel_off, uint32_t sub_len, BmfCursor *out) const {
        if (rel_off > len || sub_len > len - rel_off)
            return false;
        if (abs_offset > UINT32_MAX - rel_off)
            return false;
        out->base = base + rel_off;
        out->abs_offset = abs_offset + rel_off;
        out->len = sub_len;
        out->pos = 0u;
        return true;
    }
};

// ---------------------------------------------------------------------------
// Parser context
// ---------------------------------------------------------------------------

struct FlavorEntry {
    uint32_t offset;
    uint32_t flavor;
    bool     matched;
};

struct ParseCtx {
    BmfArena    *arena;
    BmfDocument *doc;
    FlavorEntry *flavors;
    uint32_t     flavor_count;
};

static inline BmfParseResult ok_result() {
    return BmfParseResult { BmfStatus::Ok, 0u, nullptr };
}

static inline BmfParseResult fail_result(BmfStatus st, uint32_t offset, const char *msg) {
    return BmfParseResult { st, offset, msg };
}

// ---------------------------------------------------------------------------
// UTF-16LE -> UTF-8 decoding (arena-owned, worst-case 3 bytes per BMP unit)
// ---------------------------------------------------------------------------

static BmfParseResult decode_utf16le(const BmfCursor &slice, BmfArena *arena, BmfString *out) {
    if ((slice.len & 1u) != 0u)
        return fail_result(BmfStatus::InvalidUtf16, slice.abs_offset, "odd UTF-16 byte length");

    const uint32_t units = slice.len / 2u;
    if (units == 0u) {
        char *empty = static_cast<char *>(bmf_arena_alloc(arena, 1u, 1u));
        if (!empty)
            return fail_result(BmfStatus::OutOfMemory, slice.abs_offset, "arena exhausted");
        empty[0] = '\0';
        out->ptr = empty;
        out->len = 0u;
        return ok_result();
    }

    // Worst-case UTF-8 expansion: each 16-bit code unit produces at most 3 UTF-8 bytes
    // (surrogate pairs consume 2 units and produce 4 bytes <= 6 bytes).
    if (static_cast<size_t>(units) > (SIZE_MAX - 1u) / 3u)
        return fail_result(BmfStatus::SizeExceeded, slice.abs_offset, "UTF-16 string too large");
    const size_t cap = static_cast<size_t>(units) * 3u + 1u;
    char *dst = static_cast<char *>(bmf_arena_alloc(arena, cap, 1u));
    if (!dst)
        return fail_result(BmfStatus::OutOfMemory, slice.abs_offset, "arena exhausted");

    size_t j = 0u;
    for (uint32_t i = 0u; i < units; ++i) {
        uint16_t u1 = 0u;
        slice.peek_u16_at(i * 2u, &u1);
        if (u1 == 0u)
            break;
        if (u1 < 0x80u) {
            dst[j++] = static_cast<char>(u1);
        } else if (u1 < 0x800u) {
            dst[j++] = static_cast<char>(0xC0u | (u1 >> 6));
            dst[j++] = static_cast<char>(0x80u | (u1 & 0x3Fu));
        } else if (u1 >= 0xD800u && u1 <= 0xDBFFu && (i + 1u) < units) {
            uint16_t u2 = 0u;
            slice.peek_u16_at((i + 1u) * 2u, &u2);
            if (u2 >= 0xDC00u && u2 <= 0xDFFFu) {
                const uint32_t cp = 0x10000u +
                                    ((static_cast<uint32_t>(u1) - 0xD800u) << 10) +
                                    (static_cast<uint32_t>(u2) - 0xDC00u);
                ++i;
                dst[j++] = static_cast<char>(0xF0u | (cp >> 18));
                dst[j++] = static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu));
                dst[j++] = static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
                dst[j++] = static_cast<char>(0x80u | (cp & 0x3Fu));
            } else {
                // Lone high surrogate: emit replacement character U+FFFD.
                dst[j++] = static_cast<char>(0xEFu);
                dst[j++] = static_cast<char>(0xBFu);
                dst[j++] = static_cast<char>(0xBDu);
            }
        } else {
            dst[j++] = static_cast<char>(0xE0u | (u1 >> 12));
            dst[j++] = static_cast<char>(0x80u | ((u1 >> 6) & 0x3Fu));
            dst[j++] = static_cast<char>(0x80u | (u1 & 0x3Fu));
        }
    }
    dst[j] = '\0';
    out->ptr = dst;
    out->len = static_cast<uint32_t>(j);
    return ok_result();
}

static BmfParseResult copy_bytes(const BmfCursor &slice, BmfArena *arena, BmfBytes *out) {
    out->ptr = nullptr;
    out->len = 0u;
    if (slice.len == 0u)
        return ok_result();
    uint8_t *dst = static_cast<uint8_t *>(bmf_arena_alloc(arena, slice.len, 1u));
    if (!dst)
        return fail_result(BmfStatus::OutOfMemory, slice.abs_offset, "arena exhausted");
    memcpy(dst, slice.base, slice.len);
    out->ptr = dst;
    out->len = slice.len;
    return ok_result();
}

static BmfParseResult copy_string(BmfString src, BmfArena *arena, BmfString *out) {
    if (!src.ptr) {
        out->ptr = nullptr;
        out->len = 0u;
        return ok_result();
    }
    char *dst = static_cast<char *>(bmf_arena_alloc(arena, static_cast<size_t>(src.len) + 1u, 1u));
    if (!dst)
        return fail_result(BmfStatus::OutOfMemory, 0u, "arena exhausted");
    if (src.len > 0u)
        memcpy(dst, src.ptr, src.len);
    dst[src.len] = '\0';
    out->ptr = dst;
    out->len = src.len;
    return ok_result();
}

// ---------------------------------------------------------------------------
// Value decoding (shared by qualifiers and class/instance property values)
// ---------------------------------------------------------------------------

static BmfParseResult decode_value(uint32_t raw_type, const BmfCursor &payload,
                                   BmfArena *arena, BmfValue *out) {
    memset(out, 0, sizeof(*out));
    const uint8_t dtype_raw = static_cast<uint8_t>(raw_type & 0xFFu);
    const uint32_t hi = (raw_type >> 8) & 0xFFu;
    out->data_type = is_known_data_type(dtype_raw)
                         ? static_cast<BmfDataType>(dtype_raw)
                         : BmfDataType::Unknown;
    out->is_array = (hi == 0x20u);

    if (hi != 0x00u && hi != 0x20u) {
        out->kind = BmfValueKind::RawBytes;
        out->count = payload.len;
        return copy_bytes(payload, arena, &out->raw);
    }

    if (out->is_array) {
        // Array value payload: [arr_len, 1, count, arr_data_len, elements...]
        // arr_data_len == payload.len - 12 (includes the arr_data_len field itself).
        if (payload.len < 16u)
            return fail_result(BmfStatus::Truncated, payload.abs_offset, "array payload too short");
        uint32_t arr_len = 0u, arr_pat = 0u, count = 0u, arr_data_len = 0u;
        payload.peek_u32_at(0u, &arr_len);
        payload.peek_u32_at(4u, &arr_pat);
        payload.peek_u32_at(8u, &count);
        payload.peek_u32_at(12u, &arr_data_len);
        if (arr_len != payload.len || arr_pat != 1u || arr_data_len != payload.len - 12u)
            return fail_result(BmfStatus::InvalidFormat, payload.abs_offset, "invalid array header");

        BmfCursor elems {};
        payload.subslice(16u, payload.len - 16u, &elems);

        if (out->data_type == BmfDataType::String) {
            if (count > elems.len / 2u)
                return fail_result(BmfStatus::InvalidFormat, elems.abs_offset, "string array count exceeds bounds");
            out->kind = BmfValueKind::StringArray;
            out->count = count;
            if (count == 0u)
                return ok_result();
            BmfString *arr = static_cast<BmfString *>(
                bmf_arena_calloc(arena, count, sizeof(BmfString)));
            if (!arr)
                return fail_result(BmfStatus::OutOfMemory, elems.abs_offset, "arena exhausted");
            uint32_t off = 0u;
            for (uint32_t i = 0u; i < count; ++i) {
                uint32_t start = off;
                bool found_nul = false;
                while (off + 2u <= elems.len) {
                    uint16_t u = 0u;
                    elems.peek_u16_at(off, &u);
                    off += 2u;
                    if (u == 0u) {
                        found_nul = true;
                        break;
                    }
                }
                if (!found_nul)
                    return fail_result(BmfStatus::InvalidUtf16, elems.abs_offset + start,
                                       "unterminated UTF-16 string in array");
                BmfCursor str_slice {};
                elems.subslice(start, (off - start) - 2u, &str_slice);
                BmfParseResult res = decode_utf16le(str_slice, arena, &arr[i]);
                if (res.status != BmfStatus::Ok)
                    return res;
            }
            out->str_arr = arr;
            return ok_result();
        }

        if (out->data_type == BmfDataType::Sint32) {
            if (count > elems.len / 4u || count * 4u != elems.len)
                return fail_result(BmfStatus::InvalidFormat, elems.abs_offset, "sint32 array size mismatch");
            out->kind = BmfValueKind::Sint32Array;
            out->count = count;
            if (count == 0u)
                return ok_result();
            int32_t *arr = static_cast<int32_t *>(
                bmf_arena_calloc(arena, count, sizeof(int32_t), 4u));
            if (!arr)
                return fail_result(BmfStatus::OutOfMemory, elems.abs_offset, "arena exhausted");
            for (uint32_t i = 0u; i < count; ++i) {
                uint32_t raw = 0u;
                elems.peek_u32_at(i * 4u, &raw);
                memcpy(&arr[i], &raw, sizeof(raw));
            }
            out->i32_arr = arr;
            return ok_result();
        }

        if (out->data_type == BmfDataType::Boolean) {
            if (count > 0u && count * 2u == elems.len) {
                out->kind = BmfValueKind::BooleanArray;
                out->count = count;
                bool *arr = static_cast<bool *>(bmf_arena_calloc(arena, count, sizeof(bool), 1u));
                if (!arr)
                    return fail_result(BmfStatus::OutOfMemory, elems.abs_offset, "arena exhausted");
                for (uint32_t i = 0u; i < count; ++i) {
                    uint16_t raw = 0u;
                    elems.peek_u16_at(i * 2u, &raw);
                    if (raw != 0u && raw != 0xFFFFu)
                        return fail_result(BmfStatus::InvalidFormat, elems.abs_offset + i * 2u,
                                           "invalid boolean array element");
                    arr[i] = (raw != 0u);
                }
                out->b_arr = arr;
                return ok_result();
            }
            if (count == 0u && elems.len == 0u) {
                out->kind = BmfValueKind::BooleanArray;
                out->count = 0u;
                return ok_result();
            }
        }

        out->kind = BmfValueKind::RawBytes;
        out->count = payload.len;
        return copy_bytes(payload, arena, &out->raw);
    }

    // Scalar value
    switch (out->data_type) {
        case BmfDataType::Boolean: {
            out->kind = BmfValueKind::Boolean;
            out->count = 1u;
            if (payload.len == 0u) {
                // Shorthand encoding: omitted boolean value means TRUE.
                out->b = true;
                return ok_result();
            }
            if (payload.len == 2u) {
                uint16_t v = 0u;
                payload.peek_u16_at(0u, &v);
                if (v != 0u && v != 0xFFFFu)
                    return fail_result(BmfStatus::InvalidFormat, payload.abs_offset, "invalid boolean value");
                out->b = (v != 0u);
                return ok_result();
            }
            if (payload.len == 4u) {
                uint32_t v = 0u;
                payload.peek_u32_at(0u, &v);
                if (v != 0u && v != 0xFFFFu)
                    return fail_result(BmfStatus::InvalidFormat, payload.abs_offset, "invalid boolean value");
                out->b = (v != 0u);
                return ok_result();
            }
            return fail_result(BmfStatus::InvalidFormat, payload.abs_offset, "invalid boolean length");
        }
        case BmfDataType::Sint32: {
            if (payload.len != 4u)
                return fail_result(BmfStatus::InvalidFormat, payload.abs_offset, "invalid sint32 length");
            uint32_t u = 0u;
            payload.peek_u32_at(0u, &u);
            out->kind = BmfValueKind::Sint32;
            out->count = 1u;
            memcpy(&out->i32, &u, sizeof(u));
            return ok_result();
        }
        case BmfDataType::String: {
            out->kind = BmfValueKind::String;
            out->count = 1u;
            return decode_utf16le(payload, arena, &out->str);
        }
        default: {
            out->kind = BmfValueKind::RawBytes;
            out->count = payload.len;
            return copy_bytes(payload, arena, &out->raw);
        }
    }
}

// ---------------------------------------------------------------------------
// Qualifier flavor lookup
// ---------------------------------------------------------------------------

static uint32_t claim_flavor(ParseCtx *ctx, uint32_t abs_offset) {
    uint32_t combined = 0u;
    for (uint32_t i = 0u; i < ctx->flavor_count; ++i) {
        if (ctx->flavors[i].offset == abs_offset && !ctx->flavors[i].matched) {
            ctx->flavors[i].matched = true;
            combined |= ctx->flavors[i].flavor;
        }
    }
    ctx->doc->unknown_flavor_bits |= (combined & ~static_cast<uint32_t>(BMF_FLAVOR_KNOWN_MASK));
    return combined;
}

// ---------------------------------------------------------------------------
// Qualifier, property, method, and class parsers
// ---------------------------------------------------------------------------

static BmfParseResult parse_qualifier(ParseCtx *ctx, const BmfCursor &item, BmfQualifier *out) {
    memset(out, 0, sizeof(*out));
    if (item.len < 16u)
        return fail_result(BmfStatus::Truncated, item.abs_offset, "qualifier header too short");

    uint32_t qlen = 0u, qtype = 0u, unknown = 0u, nlen = 0u;
    item.peek_u32_at(0u, &qlen);
    item.peek_u32_at(4u, &qtype);
    item.peek_u32_at(8u, &unknown);
    item.peek_u32_at(12u, &nlen);

    if (qlen != item.len)
        return fail_result(BmfStatus::InvalidFormat, item.abs_offset, "qualifier length mismatch");
    if (nlen > item.len - 16u)
        return fail_result(BmfStatus::Truncated, item.abs_offset, "qualifier name exceeds record");

    BmfCursor name_slice {}, val_slice {};
    item.subslice(16u, nlen, &name_slice);
    item.subslice(16u + nlen, item.len - 16u - nlen, &val_slice);

    out->source_offset = item.abs_offset;
    out->flavor = claim_flavor(ctx, item.abs_offset);

    BmfParseResult res = decode_utf16le(name_slice, ctx->arena, &out->name);
    if (res.status != BmfStatus::Ok)
        return res;

    return decode_value(qtype, val_slice, ctx->arena, &out->value);
}

static BmfParseResult parse_qualifier_list(ParseCtx *ctx, BmfCursor *parent,
                                           BmfQualifier **out_arr, uint32_t *out_count) {
    *out_arr = nullptr;
    *out_count = 0u;

    uint32_t block_len = 0u, count = 0u;
    if (!parent->peek_u32_at(parent->pos, &block_len) || block_len < 8u ||
        block_len > parent->remaining()) {
        return fail_result(BmfStatus::Truncated, parent->cur_abs_offset(), "invalid qualifier block");
    }

    BmfCursor block {};
    parent->subslice(parent->pos, block_len, &block);
    parent->pos += block_len;

    block.pos = 4u;
    block.read_u32(&count);
    if (count > block.remaining() / 16u)
        return fail_result(BmfStatus::InvalidFormat, block.abs_offset, "qualifier count exceeds bounds");

    if (count == 0u) {
        if (block.remaining() != 0u)
            return fail_result(BmfStatus::InvalidFormat, block.cur_abs_offset(),
                               "trailing bytes in qualifier block");
        return ok_result();
    }

    BmfQualifier *arr = static_cast<BmfQualifier *>(
        bmf_arena_calloc(ctx->arena, count, sizeof(BmfQualifier)));
    if (!arr)
        return fail_result(BmfStatus::OutOfMemory, block.abs_offset, "arena exhausted");

    for (uint32_t i = 0u; i < count; ++i) {
        uint32_t item_len = 0u;
        if (!block.peek_u32_at(block.pos, &item_len) || item_len < 16u ||
            item_len > block.remaining()) {
            return fail_result(BmfStatus::Truncated, block.cur_abs_offset(), "invalid qualifier record");
        }
        BmfCursor item {};
        block.subslice(block.pos, item_len, &item);
        block.pos += item_len;

        BmfParseResult res = parse_qualifier(ctx, item, &arr[i]);
        if (res.status != BmfStatus::Ok)
            return res;
    }

    if (block.remaining() != 0u)
        return fail_result(BmfStatus::InvalidFormat, block.cur_abs_offset(),
                           "trailing bytes in qualifier block");

    *out_arr = arr;
    *out_count = count;
    return ok_result();
}

static BmfParseResult parse_property(ParseCtx *ctx, const BmfCursor &item, BmfProperty *out) {
    memset(out, 0, sizeof(*out));
    if (item.len < 20u)
        return fail_result(BmfStatus::Truncated, item.abs_offset, "property header too short");

    uint32_t plen = 0u, ptype = 0u, pat = 0u, slen = 0u, vlen = 0u;
    item.peek_u32_at(0u, &plen);
    item.peek_u32_at(4u, &ptype);
    item.peek_u32_at(8u, &pat);
    item.peek_u32_at(12u, &slen);
    item.peek_u32_at(16u, &vlen);

    if (plen != item.len)
        return fail_result(BmfStatus::InvalidFormat, item.abs_offset, "property length mismatch");
    if (pat != 0u)
        return fail_result(BmfStatus::InvalidFormat, item.abs_offset + 8u, "invalid property pattern");

    const uint32_t hi = (ptype >> 8) & 0xFFu;
    const uint8_t lo = static_cast<uint8_t>(ptype & 0xFFu);
    if ((hi != 0x00u && hi != 0x20u) || !is_known_data_type(lo))
        return fail_result(BmfStatus::InvalidFormat, item.abs_offset + 4u, "unknown property type");

    out->type = static_cast<BmfDataType>(lo);
    out->is_array = (hi == 0x20u);

    if (vlen > item.len - 20u)
        return fail_result(BmfStatus::Truncated, item.abs_offset + 16u, "property name/value exceeds record");

    BmfCursor name_slice {};
    if (slen == 0xFFFFFFFFu) {
        item.subslice(20u, vlen, &name_slice);
        BmfParseResult res = decode_utf16le(name_slice, ctx->arena, &out->name);
        if (res.status != BmfStatus::Ok)
            return res;
    } else {
        if (slen > vlen)
            return fail_result(BmfStatus::InvalidFormat, item.abs_offset + 12u, "invalid property name length");
        item.subslice(20u, slen, &name_slice);
        BmfParseResult res = decode_utf16le(name_slice, ctx->arena, &out->name);
        if (res.status != BmfStatus::Ok)
            return res;

        BmfCursor def_slice {};
        item.subslice(20u + slen, vlen - slen, &def_slice);
        out->has_default = true;
        res = decode_value(ptype, def_slice, ctx->arena, &out->default_value);
        if (res.status != BmfStatus::Ok)
            return res;
    }

    BmfCursor tail {};
    item.subslice(20u + vlen, item.len - 20u - vlen, &tail);
    BmfParseResult res = parse_qualifier_list(ctx, &tail, &out->qualifiers, &out->qualifier_count);
    if (res.status != BmfStatus::Ok)
        return res;
    if (tail.remaining() != 0u)
        return fail_result(BmfStatus::InvalidFormat, tail.cur_abs_offset(),
                           "trailing bytes in property record");

    // Populate convenience metadata from qualifiers while preserving all raw qualifiers.
    for (uint32_t i = 0u; i < out->qualifier_count; ++i) {
        const BmfQualifier &q = out->qualifiers[i];
        if (!q.name.ptr)
            continue;
        if (q.value.kind == BmfValueKind::String && bmf_ieq(q.name.ptr, "CIMTYPE")) {
            if (out->type == BmfDataType::Object && bmf_iprefix(q.value.str.ptr, "object:")) {
                const uint32_t prefix_len = 7u;
                BmfString obj_src { q.value.str.ptr + prefix_len,
                                    q.value.str.len - prefix_len };
                res = copy_string(obj_src, ctx->arena, &out->object_type);
                if (res.status != BmfStatus::Ok)
                    return res;
            } else {
                BmfDataType cim_type = BmfDataType::Unknown;
                if (data_type_from_cimtype(q.value.str.ptr, &cim_type) &&
                    out->type == BmfDataType::Unknown) {
                    out->type = cim_type;
                }
            }
        } else if (out->is_array && q.value.kind == BmfValueKind::Sint32 &&
                   bmf_ieq(q.name.ptr, "MAX")) {
            out->has_array_max = true;
            out->array_max = q.value.i32;
        }
    }

    return ok_result();
}

static bool values_equal(const BmfValue &a, const BmfValue &b) {
    if (a.kind != b.kind || a.data_type != b.data_type || a.is_array != b.is_array ||
        a.count != b.count) {
        return false;
    }
    switch (a.kind) {
        case BmfValueKind::Empty:
            return true;
        case BmfValueKind::Boolean:
            return a.b == b.b;
        case BmfValueKind::Sint32:
            return a.i32 == b.i32;
        case BmfValueKind::String:
            return a.str.len == b.str.len &&
                   (a.str.len == 0u || memcmp(a.str.ptr, b.str.ptr, a.str.len) == 0);
        case BmfValueKind::BooleanArray:
            for (uint32_t i = 0u; i < a.count; ++i)
                if (a.b_arr[i] != b.b_arr[i]) return false;
            return true;
        case BmfValueKind::Sint32Array:
            for (uint32_t i = 0u; i < a.count; ++i)
                if (a.i32_arr[i] != b.i32_arr[i]) return false;
            return true;
        case BmfValueKind::StringArray:
            for (uint32_t i = 0u; i < a.count; ++i) {
                if (a.str_arr[i].len != b.str_arr[i].len) return false;
                if (a.str_arr[i].len > 0u &&
                    memcmp(a.str_arr[i].ptr, b.str_arr[i].ptr, a.str_arr[i].len) != 0)
                    return false;
            }
            return true;
        case BmfValueKind::RawBytes:
            return a.raw.len == b.raw.len &&
                   (a.raw.len == 0u || memcmp(a.raw.ptr, b.raw.ptr, a.raw.len) == 0);
    }
    return false;
}

static bool qualifiers_equal(const BmfQualifier &a, const BmfQualifier &b) {
    if (!a.name.ptr || !b.name.ptr)
        return false;
    if (a.name.len != b.name.len || memcmp(a.name.ptr, b.name.ptr, a.name.len) != 0)
        return false;
    return values_equal(a.value, b.value);
}

static bool properties_compatible(const BmfProperty &a, const BmfProperty &b) {
    if (!bmf_ieq(a.name.ptr, b.name.ptr))
        return false;
    if (a.type != b.type || a.is_array != b.is_array)
        return false;
    if (a.type == BmfDataType::Object && !bmf_ieq(a.object_type.ptr, b.object_type.ptr))
        return false;
    if (a.has_array_max != b.has_array_max ||
        (a.has_array_max && a.array_max != b.array_max))
        return false;
    return true;
}

static BmfParseResult parse_class_property(ParseCtx *ctx, const BmfCursor &item,
                                           BmfClass *cls, BmfProperty *out_prop,
                                           bool *out_is_meta) {
    *out_is_meta = false;
    if (item.len < 20u)
        return fail_result(BmfStatus::Truncated, item.abs_offset, "class property too short");

    uint32_t plen = 0u, ptype = 0u, pat = 0u, slen = 0u, marker = 0u;
    item.peek_u32_at(0u, &plen);
    item.peek_u32_at(4u, &ptype);
    item.peek_u32_at(8u, &pat);
    item.peek_u32_at(12u, &slen);
    item.peek_u32_at(16u, &marker);

    if (plen != item.len || pat != 0u || marker != 0xFFFFFFFFu)
        return fail_result(BmfStatus::InvalidFormat, item.abs_offset, "invalid class property header");
    if (slen > item.len - 20u)
        return fail_result(BmfStatus::Truncated, item.abs_offset + 12u, "class property name exceeds record");

    BmfCursor name_slice {}, val_slice {};
    item.subslice(20u, slen, &name_slice);
    item.subslice(20u + slen, item.len - 20u - slen, &val_slice);

    BmfString name {};
    BmfParseResult res = decode_utf16le(name_slice, ctx->arena, &name);
    if (res.status != BmfStatus::Ok)
        return res;

    BmfValue val {};
    res = decode_value(ptype, val_slice, ctx->arena, &val);
    if (res.status != BmfStatus::Ok)
        return res;

    if (val.kind == BmfValueKind::String && bmf_ieq(name.ptr, "__CLASS")) {
        cls->name = val.str;
        *out_is_meta = true;
        return ok_result();
    }
    if (val.kind == BmfValueKind::String && bmf_ieq(name.ptr, "__NAMESPACE")) {
        cls->ns = val.str;
        *out_is_meta = true;
        return ok_result();
    }
    if (val.kind == BmfValueKind::String && bmf_ieq(name.ptr, "__SUPERCLASS")) {
        cls->superclass = val.str;
        *out_is_meta = true;
        return ok_result();
    }
    if (val.kind == BmfValueKind::Sint32 && bmf_ieq(name.ptr, "__CLASSFLAGS")) {
        cls->has_class_flags = true;
        cls->class_flags = val.i32;
        *out_is_meta = true;
        return ok_result();
    }

    // Instance property assignment (e.g. Name on __Namespace, CLSID on __Win32Provider).
    memset(out_prop, 0, sizeof(*out_prop));
    out_prop->name = name;
    out_prop->type = val.data_type;
    out_prop->is_array = val.is_array;
    out_prop->has_default = true;
    out_prop->default_value = val;
    return ok_result();
}

static BmfParseResult parse_class_data(ParseCtx *ctx, const BmfCursor &data,
                                       bool with_qualifiers, uint32_t expected_qual_len,
                                       BmfClass *cls) {
    BmfCursor cur = data;

    if (with_qualifiers) {
        uint32_t qlen = 0u;
        if (!cur.peek_u32_at(0u, &qlen) || qlen != expected_qual_len || qlen > cur.len)
            return fail_result(BmfStatus::InvalidFormat, cur.abs_offset, "class qualifier length mismatch");
        BmfParseResult res = parse_qualifier_list(ctx, &cur, &cls->qualifiers, &cls->qualifier_count);
        if (res.status != BmfStatus::Ok)
            return res;
    }

    // Variables block header
    uint32_t vblock_len = 0u, vcount = 0u;
    if (!cur.peek_u32_at(cur.pos, &vblock_len) || vblock_len < 8u ||
        vblock_len > cur.remaining()) {
        return fail_result(BmfStatus::Truncated, cur.cur_abs_offset(), "invalid variables block");
    }

    BmfCursor vblock {};
    cur.subslice(cur.pos, vblock_len, &vblock);
    cur.pos += vblock_len;

    vblock.pos = 4u;
    vblock.read_u32(&vcount);
    if (vcount > vblock.remaining() / 20u)
        return fail_result(BmfStatus::InvalidFormat, vblock.abs_offset, "variable count exceeds bounds");

    // Count trailing class/instance properties as well to allocate once.
    uint32_t trailing_count = 0u;
    {
        BmfCursor scan = cur;
        while (scan.remaining() > 0u) {
            uint32_t tlen = 0u;
            if (!scan.peek_u32_at(scan.pos, &tlen) || tlen < 20u || tlen > scan.remaining())
                return fail_result(BmfStatus::Truncated, scan.cur_abs_offset(),
                                   "invalid trailing class property");
            scan.pos += tlen;
            ++trailing_count;
        }
    }

    const uint32_t max_props = vcount + trailing_count;
    BmfProperty *props = nullptr;
    if (max_props > 0u) {
        props = static_cast<BmfProperty *>(
            bmf_arena_calloc(ctx->arena, max_props, sizeof(BmfProperty)));
        if (!props)
            return fail_result(BmfStatus::OutOfMemory, vblock.abs_offset, "arena exhausted");
    }

    uint32_t prop_count = 0u;
    if (vcount > 0u && !props)
        return fail_result(BmfStatus::OutOfMemory, vblock.abs_offset, "arena exhausted");

    for (uint32_t i = 0u; i < vcount; ++i) {
        uint32_t ilen = 0u;
        if (!vblock.peek_u32_at(vblock.pos, &ilen) || ilen < 20u || ilen > vblock.remaining())
            return fail_result(BmfStatus::Truncated, vblock.cur_abs_offset(), "invalid variable record");

        BmfCursor item {};
        vblock.subslice(vblock.pos, ilen, &item);
        vblock.pos += ilen;

        uint32_t marker = 0u;
        item.peek_u32_at(16u, &marker);
        if (marker == 0xFFFFFFFFu) {
            bool is_meta = false;
            BmfProperty tmp {};
            BmfParseResult res = parse_class_property(ctx, item, cls, &tmp, &is_meta);
            if (res.status != BmfStatus::Ok)
                return res;
            if (!is_meta && props && prop_count < max_props)
                props[prop_count++] = tmp;
        } else {
            if (!props || prop_count >= max_props)
                return fail_result(BmfStatus::OutOfMemory, item.abs_offset, "arena exhausted");
            BmfParseResult res = parse_property(ctx, item, &props[prop_count]);
            if (res.status != BmfStatus::Ok)
                return res;
            ++prop_count;
        }
    }

    if (vblock.remaining() != 0u)
        return fail_result(BmfStatus::InvalidFormat, vblock.cur_abs_offset(),
                           "trailing bytes in variables block");

    // Parse trailing class/instance properties.
    while (cur.remaining() > 0u) {
        uint32_t ilen = 0u;
        cur.peek_u32_at(cur.pos, &ilen);
        BmfCursor item {};
        cur.subslice(cur.pos, ilen, &item);
        cur.pos += ilen;

        bool is_meta = false;
        BmfProperty tmp {};
        BmfParseResult res = parse_class_property(ctx, item, cls, &tmp, &is_meta);
        if (res.status != BmfStatus::Ok)
            return res;
        if (!is_meta && props && prop_count < max_props)
            props[prop_count++] = tmp;
    }

    cls->properties = (prop_count > 0u) ? props : nullptr;
    cls->property_count = prop_count;

    // Extract normalized GUID from class-level guid/GUID qualifier if present.
    for (uint32_t i = 0u; i < cls->qualifier_count; ++i) {
        const BmfQualifier &q = cls->qualifiers[i];
        if (q.value.kind == BmfValueKind::String && bmf_ieq(q.name.ptr, "guid")) {
            bmf_normalize_guid(q.value.str, ctx->arena, &cls->guid);
            break;
        }
    }

    return ok_result();
}

static BmfParseResult parse_method_parameters(ParseCtx *ctx, const BmfCursor &sec,
                                              BmfMethod *method) {
    if (sec.len < 16u)
        return fail_result(BmfStatus::Truncated, sec.abs_offset, "parameter section too short");

    uint32_t pat = 0u, pblock_count = 0u, pblocks_len = 0u;
    sec.peek_u32_at(4u, &pat);
    sec.peek_u32_at(8u, &pblock_count);
    sec.peek_u32_at(12u, &pblocks_len);
    if (pat != 1u)
        return fail_result(BmfStatus::InvalidFormat, sec.abs_offset + 4u, "invalid parameter pattern");
    if (pblocks_len > sec.len - 12u || pblocks_len + 12u != sec.len)
        return fail_result(BmfStatus::InvalidFormat, sec.abs_offset + 12u, "parameter section length mismatch");

    if (pblock_count == 0u)
        return ok_result();

    BmfCursor cur {};
    sec.subslice(16u, sec.len - 16u, &cur);
    if (pblock_count > cur.len / 20u)
        return fail_result(BmfStatus::InvalidFormat, cur.abs_offset, "parameter block count exceeds bounds");

    BmfClass *blocks = static_cast<BmfClass *>(
        bmf_arena_calloc(ctx->arena, pblock_count, sizeof(BmfClass)));
    if (!blocks)
        return fail_result(BmfStatus::OutOfMemory, cur.abs_offset, "arena exhausted");

    uint32_t total_vars = 0u;
    for (uint32_t i = 0u; i < pblock_count; ++i) {
        uint32_t plen = 0u, ptype = 0u, ppat = 0u, data_len = 0u, kind = 0u;
        if (!cur.peek_u32_at(cur.pos, &plen) || plen < 20u || plen > cur.remaining())
            return fail_result(BmfStatus::Truncated, cur.cur_abs_offset(), "invalid parameter block");
        BmfCursor blk {};
        cur.subslice(cur.pos, plen, &blk);
        cur.pos += plen;

        blk.peek_u32_at(4u, &ptype);
        blk.peek_u32_at(8u, &ppat);
        blk.peek_u32_at(12u, &data_len);
        blk.peek_u32_at(16u, &kind);
        if (ptype != 0xFFFFFFFFu || ppat != 0u || kind != 1u || data_len > blk.len - 20u)
            return fail_result(BmfStatus::InvalidFormat, blk.abs_offset, "invalid __PARAMETERS header");

        BmfCursor data {};
        blk.subslice(20u, data_len, &data);
        BmfParseResult res = parse_class_data(ctx, data, false, 0u, &blocks[i]);
        if (res.status != BmfStatus::Ok)
            return res;
        if (!bmf_ieq(blocks[i].name.ptr, "__PARAMETERS"))
            return fail_result(BmfStatus::InvalidFormat, blk.abs_offset, "expected __PARAMETERS block");
        total_vars += blocks[i].property_count;
    }

    if (cur.remaining() != 0u)
        return fail_result(BmfStatus::InvalidFormat, cur.cur_abs_offset(),
                           "trailing bytes in parameter section");

    if (total_vars == 0u)
        return ok_result();

    // First pass: inspect IDs and ReturnValue across all __PARAMETERS blocks.
    uint8_t *seen_id = static_cast<uint8_t *>(
        bmf_arena_calloc(ctx->arena, total_vars, sizeof(uint8_t), 1u));
    if (!seen_id)
        return fail_result(BmfStatus::OutOfMemory, sec.abs_offset, "arena exhausted");

    bool can_merge = true;
    uint32_t ret_count = 0u;
    uint32_t max_id_plus_one = 0u;
    uint32_t non_ret_vars = 0u;

    for (uint32_t i = 0u; i < pblock_count; ++i) {
        for (uint32_t j = 0u; j < blocks[i].property_count; ++j) {
            const BmfProperty &p = blocks[i].properties[j];
            const bool is_ret = bmf_ieq(p.name.ptr, "ReturnValue");
            int32_t id = -1;
            uint32_t id_hits = 0u;
            for (uint32_t k = 0u; k < p.qualifier_count; ++k) {
                const BmfQualifier &q = p.qualifiers[k];
                if (q.value.kind == BmfValueKind::Sint32 && bmf_ieq(q.name.ptr, "ID")) {
                    id = q.value.i32;
                    ++id_hits;
                }
            }
            if (is_ret) {
                ++ret_count;
                if (id_hits > 0u || ret_count > 1u)
                    can_merge = false;
            } else {
                ++non_ret_vars;
                if (id_hits != 1u || id < 0 || static_cast<uint32_t>(id) >= total_vars) {
                    can_merge = false;
                } else {
                    seen_id[id] = 1u;
                    if (static_cast<uint32_t>(id) + 1u > max_id_plus_one)
                        max_id_plus_one = static_cast<uint32_t>(id) + 1u;
                }
            }
        }
    }

    if (can_merge) {
        for (uint32_t i = 0u; i < max_id_plus_one; ++i) {
            if (!seen_id[i]) {
                can_merge = false;
                break;
            }
        }
    }

    auto extract_direction = [](const BmfProperty &p) -> BmfParamDirection {
        bool is_in = false;
        bool is_out = false;
        for (uint32_t k = 0u; k < p.qualifier_count; ++k) {
            const BmfQualifier &q = p.qualifiers[k];
            if (q.value.kind == BmfValueKind::Boolean && q.value.b) {
                if (bmf_ieq(q.name.ptr, "in")) is_in = true;
                else if (bmf_ieq(q.name.ptr, "out")) is_out = true;
            }
        }
        if (is_in && is_out) return BmfParamDirection::InOut;
        if (is_in) return BmfParamDirection::In;
        if (is_out) return BmfParamDirection::Out;
        return BmfParamDirection::Unknown;
    };

    auto combine_direction = [](BmfParamDirection a, BmfParamDirection b) -> BmfParamDirection {
        const bool is_in = (a == BmfParamDirection::In || a == BmfParamDirection::InOut ||
                            b == BmfParamDirection::In || b == BmfParamDirection::InOut);
        const bool is_out = (a == BmfParamDirection::Out || a == BmfParamDirection::InOut ||
                             b == BmfParamDirection::Out || b == BmfParamDirection::InOut);
        if (is_in && is_out) return BmfParamDirection::InOut;
        if (is_in) return BmfParamDirection::In;
        if (is_out) return BmfParamDirection::Out;
        return BmfParamDirection::Unknown;
    };

    if (can_merge) {
        // Verify duplicate IDs refer to compatible parameters before merging.
        BmfMethodParam *params = nullptr;
        if (max_id_plus_one > 0u) {
            params = static_cast<BmfMethodParam *>(
                bmf_arena_calloc(ctx->arena, max_id_plus_one, sizeof(BmfMethodParam)));
            if (!params)
                return fail_result(BmfStatus::OutOfMemory, sec.abs_offset, "arena exhausted");
        }
        uint8_t *filled = static_cast<uint8_t *>(
            bmf_arena_calloc(ctx->arena, total_vars, sizeof(uint8_t), 1u));
        if (!filled)
            return fail_result(BmfStatus::OutOfMemory, sec.abs_offset, "arena exhausted");

        // Pre-compute max qualifier count per ID for single allocation.
        uint32_t *qual_cap = static_cast<uint32_t *>(
            bmf_arena_calloc(ctx->arena, total_vars, sizeof(uint32_t), 4u));
        if (!qual_cap)
            return fail_result(BmfStatus::OutOfMemory, sec.abs_offset, "arena exhausted");

        for (uint32_t i = 0u; i < pblock_count && can_merge; ++i) {
            for (uint32_t j = 0u; j < blocks[i].property_count; ++j) {
                const BmfProperty &p = blocks[i].properties[j];
                if (bmf_ieq(p.name.ptr, "ReturnValue"))
                    continue;
                int32_t id = -1;
                for (uint32_t k = 0u; k < p.qualifier_count; ++k) {
                    if (p.qualifiers[k].value.kind == BmfValueKind::Sint32 &&
                        bmf_ieq(p.qualifiers[k].name.ptr, "ID")) {
                        id = p.qualifiers[k].value.i32;
                        break;
                    }
                }
                if (id < 0 || static_cast<uint32_t>(id) >= total_vars) {
                    can_merge = false;
                    break;
                }
                qual_cap[id] += p.qualifier_count;
            }
        }

        for (uint32_t i = 0u; i < pblock_count && can_merge; ++i) {
            for (uint32_t j = 0u; j < blocks[i].property_count; ++j) {
                const BmfProperty &p = blocks[i].properties[j];
                if (bmf_ieq(p.name.ptr, "ReturnValue")) {
                    method->has_return_value = true;
                    method->return_value = p;
                    continue;
                }
                int32_t id = -1;
                for (uint32_t k = 0u; k < p.qualifier_count; ++k) {
                    if (p.qualifiers[k].value.kind == BmfValueKind::Sint32 &&
                        bmf_ieq(p.qualifiers[k].name.ptr, "ID")) {
                        id = p.qualifiers[k].value.i32;
                        break;
                    }
                }
                if (!params || id < 0 || static_cast<uint32_t>(id) >= max_id_plus_one) {
                    can_merge = false;
                    break;
                }
                const BmfParamDirection dir = extract_direction(p);
                if (!filled[id]) {
                    params[id].prop = p;
                    params[id].prop.qualifiers = nullptr;
                    params[id].prop.qualifier_count = 0u;
                    if (qual_cap[id] > 0u) {
                        params[id].prop.qualifiers = static_cast<BmfQualifier *>(
                            bmf_arena_calloc(ctx->arena, qual_cap[id], sizeof(BmfQualifier)));
                        if (!params[id].prop.qualifiers)
                            return fail_result(BmfStatus::OutOfMemory, sec.abs_offset, "arena exhausted");
                    }
                    params[id].direction = dir;
                    params[id].id = id;
                    filled[id] = 1u;
                } else {
                    if (!properties_compatible(params[id].prop, p)) {
                        can_merge = false;
                        break;
                    }
                    params[id].direction = combine_direction(params[id].direction, dir);
                }

                // Append non-duplicate qualifiers (keeping ID/in/out for lossless AST).
                for (uint32_t k = 0u; k < p.qualifier_count; ++k) {
                    bool dup = false;
                    for (uint32_t l = 0u; l < params[id].prop.qualifier_count; ++l) {
                        if (params[id].prop.qualifiers &&
                            qualifiers_equal(params[id].prop.qualifiers[l], p.qualifiers[k])) {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup && params[id].prop.qualifiers &&
                        params[id].prop.qualifier_count < qual_cap[id]) {
                        params[id].prop.qualifiers[params[id].prop.qualifier_count++] =
                            p.qualifiers[k];
                    }
                }
            }
        }

        if (can_merge) {
            method->params = params;
            method->param_count = max_id_plus_one;
            method->params_merged_by_id = true;
            return ok_result();
        }
    }

    // Fallback for OEM blobs with missing, duplicate-incompatible, or non-contiguous IDs:
    // preserve non-ReturnValue parameters in declaration order.
    method->has_return_value = false;
    BmfMethodParam *params = nullptr;
    if (non_ret_vars > 0u) {
        params = static_cast<BmfMethodParam *>(
            bmf_arena_calloc(ctx->arena, non_ret_vars, sizeof(BmfMethodParam)));
        if (!params)
            return fail_result(BmfStatus::OutOfMemory, sec.abs_offset, "arena exhausted");
    }
    uint32_t out_idx = 0u;
    for (uint32_t i = 0u; i < pblock_count; ++i) {
        for (uint32_t j = 0u; j < blocks[i].property_count; ++j) {
            const BmfProperty &p = blocks[i].properties[j];
            if (bmf_ieq(p.name.ptr, "ReturnValue") && !method->has_return_value) {
                method->has_return_value = true;
                method->return_value = p;
                continue;
            }
            if (out_idx >= non_ret_vars)
                continue;
            int32_t id = -1;
            for (uint32_t k = 0u; k < p.qualifier_count; ++k) {
                if (p.qualifiers[k].value.kind == BmfValueKind::Sint32 &&
                    bmf_ieq(p.qualifiers[k].name.ptr, "ID")) {
                    id = p.qualifiers[k].value.i32;
                    break;
                }
            }
            params[out_idx].prop = p;
            params[out_idx].direction = extract_direction(p);
            params[out_idx].id = id;
            ++out_idx;
        }
    }
    method->params = (out_idx > 0u) ? params : nullptr;
    method->param_count = out_idx;
    method->params_merged_by_id = false;
    return ok_result();
}

static BmfParseResult parse_method(ParseCtx *ctx, const BmfCursor &item, BmfMethod *out) {
    memset(out, 0, sizeof(*out));
    if (item.len < 20u)
        return fail_result(BmfStatus::Truncated, item.abs_offset, "method header too short");

    uint32_t mlen = 0u, mtype = 0u, pat = 0u, nlen = 0u, plen = 0u;
    item.peek_u32_at(0u, &mlen);
    item.peek_u32_at(4u, &mtype);
    item.peek_u32_at(8u, &pat);
    item.peek_u32_at(12u, &nlen);
    item.peek_u32_at(16u, &plen);

    if (mlen != item.len)
        return fail_result(BmfStatus::InvalidFormat, item.abs_offset, "method length mismatch");
    if (mtype != 0x00u && mtype != 0x200Du)
        return fail_result(BmfStatus::InvalidFormat, item.abs_offset + 4u, "unknown method type");
    if (pat != 0u)
        return fail_result(BmfStatus::InvalidFormat, item.abs_offset + 8u, "invalid method pattern");
    if (plen > item.len - 20u)
        return fail_result(BmfStatus::Truncated, item.abs_offset + 16u, "method payload exceeds record");

    if (nlen == 0xFFFFFFFFu) {
        BmfCursor name_slice {};
        item.subslice(20u, plen, &name_slice);
        BmfParseResult res = decode_utf16le(name_slice, ctx->arena, &out->name);
        if (res.status != BmfStatus::Ok)
            return res;
    } else {
        if (nlen > plen)
            return fail_result(BmfStatus::InvalidFormat, item.abs_offset + 12u, "invalid method name length");
        BmfCursor name_slice {}, param_slice {};
        item.subslice(20u, nlen, &name_slice);
        item.subslice(20u + nlen, plen - nlen, &param_slice);

        BmfParseResult res = decode_utf16le(name_slice, ctx->arena, &out->name);
        if (res.status != BmfStatus::Ok)
            return res;

        res = parse_method_parameters(ctx, param_slice, out);
        if (res.status != BmfStatus::Ok)
            return res;
    }

    BmfCursor tail {};
    item.subslice(20u + plen, item.len - 20u - plen, &tail);
    BmfParseResult res = parse_qualifier_list(ctx, &tail, &out->qualifiers, &out->qualifier_count);
    if (res.status != BmfStatus::Ok)
        return res;
    if (tail.remaining() != 0u)
        return fail_result(BmfStatus::InvalidFormat, tail.cur_abs_offset(),
                           "trailing bytes in method record");

    return ok_result();
}

static BmfParseResult parse_class(ParseCtx *ctx, const BmfCursor &item, BmfClass *out) {
    memset(out, 0, sizeof(*out));
    if (item.len < 8u)
        return fail_result(BmfStatus::Truncated, item.abs_offset, "class header too short");

    uint32_t clen = 0u, ctype = 0u;
    item.peek_u32_at(0u, &clen);
    item.peek_u32_at(4u, &ctype);
    if (clen != item.len)
        return fail_result(BmfStatus::InvalidFormat, item.abs_offset, "class length mismatch");
    if (ctype != 0u)
        return fail_result(BmfStatus::InvalidFormat, item.abs_offset + 4u, "invalid class type");
    if (item.len < 20u)
        return ok_result();  // empty placeholder class

    uint32_t qual_len = 0u, data_len = 0u, pat = 0u;
    item.peek_u32_at(8u, &qual_len);
    item.peek_u32_at(12u, &data_len);
    item.peek_u32_at(16u, &pat);

    if (pat != 0u && pat != 1u)
        return fail_result(BmfStatus::InvalidFormat, item.abs_offset + 16u, "invalid class pattern");
    if (data_len > item.len - 20u || qual_len > data_len)
        return fail_result(BmfStatus::Truncated, item.abs_offset + 12u, "class data exceeds record");

    out->is_instance = (pat == 1u);

    BmfCursor data_slice {};
    item.subslice(20u, data_len, &data_slice);
    BmfParseResult res = parse_class_data(ctx, data_slice, true, qual_len, out);
    if (res.status != BmfStatus::Ok)
        return res;

    BmfCursor tail {};
    item.subslice(20u + data_len, item.len - 20u - data_len, &tail);
    if (tail.remaining() == 0u)
        return ok_result();

    uint32_t mblock_len = 0u, mcount = 0u;
    if (!tail.peek_u32_at(0u, &mblock_len) || mblock_len < 8u || mblock_len > tail.remaining())
        return fail_result(BmfStatus::Truncated, tail.abs_offset, "invalid methods block");

    BmfCursor mblock {};
    tail.subslice(0u, mblock_len, &mblock);
    mblock.pos = 4u;
    mblock.read_u32(&mcount);
    if (mcount > mblock.remaining() / 20u)
        return fail_result(BmfStatus::InvalidFormat, mblock.abs_offset, "method count exceeds bounds");

    if (mcount > 0u) {
        BmfMethod *methods = static_cast<BmfMethod *>(
            bmf_arena_calloc(ctx->arena, mcount, sizeof(BmfMethod)));
        if (!methods)
            return fail_result(BmfStatus::OutOfMemory, mblock.abs_offset, "arena exhausted");

        for (uint32_t i = 0u; i < mcount; ++i) {
            uint32_t mlen = 0u;
            if (!mblock.peek_u32_at(mblock.pos, &mlen) || mlen < 20u || mlen > mblock.remaining())
                return fail_result(BmfStatus::Truncated, mblock.cur_abs_offset(), "invalid method record");
            BmfCursor mitem {};
            mblock.subslice(mblock.pos, mlen, &mitem);
            mblock.pos += mlen;

            res = parse_method(ctx, mitem, &methods[i]);
            if (res.status != BmfStatus::Ok)
                return res;
        }
        out->methods = methods;
        out->method_count = mcount;
    }

    if (mblock.remaining() != 0u)
        return fail_result(BmfStatus::InvalidFormat, mblock.cur_abs_offset(),
                           "trailing bytes in methods block");

    return ok_result();
}

// ---------------------------------------------------------------------------
// Top-level entry point
// ---------------------------------------------------------------------------

BmfParseResult bmf_parse(const uint8_t *data, size_t size,
                         BmfArena *arena, BmfDocument *out_doc) {
    if (!data || !arena || !out_doc)
        return fail_result(BmfStatus::InvalidArgument, 0u, "null argument");
    memset(out_doc, 0, sizeof(*out_doc));

    if (size > UINT32_MAX)
        return fail_result(BmfStatus::SizeExceeded, 0u, "BMF buffer exceeds 4 GiB");
    if (size < 20u)
        return fail_result(BmfStatus::Truncated, 0u, "BMF buffer too short");

    BmfCursor file { data, 0u, static_cast<uint32_t>(size), 0u };
    uint32_t magic = 0u, first_len = 0u;
    file.peek_u32_at(0u, &magic);
    file.peek_u32_at(4u, &first_len);

    if (magic != BMF_MAGIC)
        return fail_result(BmfStatus::BadMagic, 0u, "bad FOMB magic");
    if (first_len < 20u)
        return fail_result(BmfStatus::InvalidHeader, 4u, "first section length < 20");
    if (first_len > file.len)
        return fail_result(BmfStatus::Truncated, 4u, "first section exceeds buffer");

    ParseCtx ctx {};
    ctx.arena = arena;
    ctx.doc = out_doc;

    // Optional BMOFQUALFLAVOR11 footer table.
    if (first_len < file.len) {
        const uint32_t footer_len = file.len - first_len;
        if (footer_len < 20u)
            return fail_result(BmfStatus::Truncated, first_len, "flavor footer too short");
        if (memcmp(data + first_len, "BMOFQUALFLAVOR11", 16u) != 0)
            return fail_result(BmfStatus::InvalidFormat, first_len, "invalid flavor footer magic");

        uint32_t fcount = 0u;
        file.peek_u32_at(first_len + 16u, &fcount);
        const uint32_t table_bytes = footer_len - 20u;
        if (fcount > table_bytes / 8u || fcount * 8u != table_bytes)
            return fail_result(BmfStatus::InvalidFormat, first_len + 16u,
                               "flavor table size mismatch");

        if (fcount > 0u) {
            ctx.flavors = static_cast<FlavorEntry *>(
                bmf_arena_calloc(arena, fcount, sizeof(FlavorEntry)));
            if (!ctx.flavors)
                return fail_result(BmfStatus::OutOfMemory, first_len + 20u, "arena exhausted");
            ctx.flavor_count = fcount;
            for (uint32_t i = 0u; i < fcount; ++i) {
                uint32_t off = 0u, flv = 0u;
                file.peek_u32_at(first_len + 20u + i * 8u, &off);
                file.peek_u32_at(first_len + 20u + i * 8u + 4u, &flv);
                if (off == 0u || off >= first_len) {
                    memset(out_doc, 0, sizeof(*out_doc));
                    return fail_result(BmfStatus::InvalidOffset, first_len + 20u + i * 8u,
                                       "flavor offset out of range");
                }
                ctx.flavors[i].offset = off;
                ctx.flavors[i].flavor = flv;
                ctx.flavors[i].matched = false;
            }
        }
        out_doc->flavor_entry_count = fcount;
    }

    // Root section: [8, first_len)
    BmfCursor root {};
    file.subslice(8u, first_len - 8u, &root);

    uint32_t p1 = 0u, p2 = 0u, class_count = 0u;
    root.read_u32(&p1);
    root.read_u32(&p2);
    root.read_u32(&class_count);
    if (p1 != 1u || p2 != 1u) {
        memset(out_doc, 0, sizeof(*out_doc));
        return fail_result(BmfStatus::InvalidHeader, root.abs_offset, "invalid root pattern");
    }
    if (class_count > root.remaining() / 8u) {
        memset(out_doc, 0, sizeof(*out_doc));
        return fail_result(BmfStatus::InvalidFormat, root.abs_offset + 8u,
                           "class count exceeds bounds");
    }

    if (class_count > 0u) {
        BmfClass *objects = static_cast<BmfClass *>(
            bmf_arena_calloc(arena, class_count, sizeof(BmfClass)));
        if (!objects) {
            memset(out_doc, 0, sizeof(*out_doc));
            return fail_result(BmfStatus::OutOfMemory, root.cur_abs_offset(), "arena exhausted");
        }
        for (uint32_t i = 0u; i < class_count; ++i) {
            uint32_t clen = 0u;
            if (!root.peek_u32_at(root.pos, &clen) || clen < 8u || clen > root.remaining()) {
                memset(out_doc, 0, sizeof(*out_doc));
                return fail_result(BmfStatus::Truncated, root.cur_abs_offset(),
                                   "invalid class record");
            }
            BmfCursor cslice {};
            root.subslice(root.pos, clen, &cslice);
            root.pos += clen;

            BmfParseResult res = parse_class(&ctx, cslice, &objects[i]);
            if (res.status != BmfStatus::Ok) {
                memset(out_doc, 0, sizeof(*out_doc));
                return res;
            }
        }
        out_doc->objects = objects;
        out_doc->object_count = class_count;
    }

    if (root.remaining() != 0u) {
        const uint32_t err_off = root.cur_abs_offset();
        memset(out_doc, 0, sizeof(*out_doc));
        return fail_result(BmfStatus::InvalidFormat, err_off, "trailing bytes in root section");
    }

    uint32_t unmatched = 0u;
    for (uint32_t i = 0u; i < ctx.flavor_count; ++i) {
        if (!ctx.flavors[i].matched)
            ++unmatched;
    }
    out_doc->unmatched_flavors = unmatched;
    return ok_result();
}
