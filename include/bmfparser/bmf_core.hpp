//  SPDX-License-Identifier: GPL-2.0-only
//
//  bmf_core.hpp
//  bmfparser
//
//  Layer 2: Freestanding C++14 bounds-checked BMF parser producing a lossless,
//  arena-backed BmfDocument AST. Zero STL, exception, RTTI, or OS dependencies.

#ifndef BMFPARSER_BMF_CORE_HPP
#define BMFPARSER_BMF_CORE_HPP

#include "bmfparser/bmf_codec.hpp"

#include <stddef.h>
#include <stdint.h>

// ---------------------------------------------------------------------------
// Caller-supplied allocator + bump arena (single-shot teardown on error/done)
// ---------------------------------------------------------------------------

struct BmfAllocator {
    void *(*alloc)(size_t bytes, void *ctx);
    void  (*free)(void *ptr, size_t bytes, void *ctx);
    void  *ctx;
};

struct BmfArenaChunk;

struct BmfArena {
    BmfAllocator   allocator;
    BmfArenaChunk *head;
    size_t         chunk_size;
    size_t         total_bytes;
    size_t         max_bytes;
};

static constexpr size_t BMF_DEFAULT_ARENA_CHUNK = 16u * 1024u;
static constexpr size_t BMF_DEFAULT_ARENA_MAX   = 16u * 1024u * 1024u;

void  bmf_arena_init(BmfArena *arena, BmfAllocator allocator,
                     size_t max_bytes = BMF_DEFAULT_ARENA_MAX,
                     size_t chunk_size = BMF_DEFAULT_ARENA_CHUNK);
void *bmf_arena_alloc(BmfArena *arena, size_t bytes, size_t align = 8u);
void *bmf_arena_calloc(BmfArena *arena, size_t count, size_t elem_size,
                       size_t align = 8u);
void  bmf_arena_destroy(BmfArena *arena);

// ---------------------------------------------------------------------------
// CIM / BMF data types & qualifier flavor bits
// ---------------------------------------------------------------------------

// Matches CIM / Windows BMF binary type identifiers (pali/bmfdec bmfparse.c).
enum class BmfDataType : uint8_t {
    Unknown  = 0x00,
    Sint16   = 0x02,
    Sint32   = 0x03,
    Real32   = 0x04,
    Real64   = 0x05,
    String   = 0x08,
    Boolean  = 0x0B,
    Object   = 0x0D,
    Sint8    = 0x10,
    Uint8    = 0x11,
    Uint16   = 0x12,
    Uint32   = 0x13,
    Sint64   = 0x14,
    Uint64   = 0x15,
    Datetime = 0x65,
    Char16   = 0x67,
};

const char *bmf_data_type_name(BmfDataType type);

enum BmfQualifierFlavor : uint32_t {
    BMF_FLAVOR_TO_INSTANCE      = 1u << 0,
    BMF_FLAVOR_TO_SUBCLASS      = 1u << 1,
    BMF_FLAVOR_DISABLE_OVERRIDE = 1u << 4,
    BMF_FLAVOR_AMENDED          = 1u << 7,
    BMF_FLAVOR_KNOWN_MASK       = BMF_FLAVOR_TO_INSTANCE |
                                  BMF_FLAVOR_TO_SUBCLASS |
                                  BMF_FLAVOR_DISABLE_OVERRIDE |
                                  BMF_FLAVOR_AMENDED,
};

enum class BmfParamDirection : uint8_t {
    Unknown = 0,
    In,
    Out,
    InOut,
};

// ---------------------------------------------------------------------------
// Arena-owned strings, bytes, values, and AST nodes
// ---------------------------------------------------------------------------

struct BmfString {
    const char *ptr;   // NUL-terminated UTF-8 owned by BmfArena (or nullptr)
    uint32_t    len;   // byte length excluding NUL terminator

    bool empty() const { return !ptr || len == 0u; }
};

struct BmfBytes {
    const uint8_t *ptr;
    uint32_t       len;
};

enum class BmfValueKind : uint8_t {
    Empty = 0,
    Boolean,
    Sint32,
    String,
    BooleanArray,
    Sint32Array,
    StringArray,
    RawBytes,
};

struct BmfValue {
    BmfValueKind kind;
    BmfDataType  data_type;
    bool         is_array;
    uint32_t     count;   // 1 for scalar, N for array, byte len for RawBytes
    union {
        bool             b;
        int32_t          i32;
        BmfString        str;
        const bool      *b_arr;
        const int32_t   *i32_arr;
        const BmfString *str_arr;
        BmfBytes         raw;
    };
};

struct BmfQualifier {
    BmfString name;
    BmfValue  value;
    uint32_t  flavor;          // BMOFQUALFLAVOR11 bitmask
    uint32_t  source_offset;   // byte offset from start of decompressed BMF
};

struct BmfProperty {
    BmfString     name;
    BmfDataType   type;
    bool          is_array;
    BmfString     object_type;      // extracted from CIMTYPE "object:<Class>"
    bool          has_array_max;
    int32_t       array_max;        // extracted from MAX on arrays
    bool          has_default;
    BmfValue      default_value;
    BmfQualifier *qualifiers;
    uint32_t      qualifier_count;
};

struct BmfMethodParam {
    BmfProperty       prop;
    BmfParamDirection direction;
    int32_t           id;           // -1 if no valid ID qualifier
};

struct BmfMethod {
    BmfString       name;
    BmfQualifier   *qualifiers;
    uint32_t        qualifier_count;
    BmfMethodParam *params;
    uint32_t        param_count;
    bool            has_return_value;
    BmfProperty     return_value;
    bool            params_merged_by_id;
};

struct BmfClass {
    bool          is_instance;      // header pattern == 1 (instance of Class)
    BmfString     name;             // __CLASS
    BmfString     superclass;       // __SUPERCLASS
    BmfString     ns;               // __NAMESPACE
    bool          has_class_flags;
    int32_t       class_flags;      // __CLASSFLAGS
    BmfString     guid;             // normalized lowercase RFC-4122 if present
    BmfQualifier *qualifiers;
    uint32_t      qualifier_count;
    BmfProperty  *properties;
    uint32_t      property_count;
    BmfMethod    *methods;
    uint32_t      method_count;
};

struct BmfDocument {
    BmfClass *objects;              // preserves declaration order & duplicates
    uint32_t  object_count;
    uint32_t  flavor_entry_count;
    uint32_t  unmatched_flavors;
    uint32_t  unknown_flavor_bits;
};

struct BmfParseResult {
    BmfStatus   status;
    uint32_t    error_offset;
    const char *error_msg;
};

// Parse a decompressed BMF buffer into an arena-backed BmfDocument.
// On failure, *out_doc is zeroed and the caller simply destroys the arena.
BmfParseResult bmf_parse(const uint8_t *data, size_t size,
                         BmfArena *arena, BmfDocument *out_doc);

// ---------------------------------------------------------------------------
// Kernel-safe ASCII case-insensitive and GUID helpers
// ---------------------------------------------------------------------------

bool bmf_ieq(const char *a, const char *b);
bool bmf_iprefix(const char *s, const char *prefix);
bool bmf_normalize_guid(BmfString raw, BmfArena *arena, BmfString *out);

#endif  // BMFPARSER_BMF_CORE_HPP
