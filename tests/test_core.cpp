//  SPDX-License-Identifier: GPL-2.0-only
//
//  test_core.cpp
//  bmfparser
//
//  ASan/UBSan unit and real-sample AST tests for Stage 2 (bmf_core + bmf_emit_ast).

#include "bmfparser/bmf_codec.hpp"
#include "bmfparser/bmf_core.hpp"
#include "bmfparser/bmf_emit.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            ++g_failures;                                                        \
        }                                                                        \
    } while (0)

// ---------------------------------------------------------------------------
// Minimal binary BMF builder for synthetic fixtures
// ---------------------------------------------------------------------------

namespace {

struct Buf {
    std::vector<uint8_t> b;

    void u16(uint16_t v) {
        b.push_back(static_cast<uint8_t>(v & 0xFFu));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    }
    void u32(uint32_t v) {
        b.push_back(static_cast<uint8_t>(v & 0xFFu));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
        b.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
        b.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    }
    void i32(int32_t v) {
        uint32_t u = 0;
        memcpy(&u, &v, sizeof(u));
        u32(u);
    }
    void raw(const void *p, size_t n) {
        const auto *s = static_cast<const uint8_t *>(p);
        b.insert(b.end(), s, s + n);
    }
    void raw(const Buf &other) {
        b.insert(b.end(), other.b.begin(), other.b.end());
    }
    void utf16_ascii(const char *s, bool nul = true) {
        for (const char *p = s; *p; ++p)
            u16(static_cast<uint8_t>(*p));
        if (nul) u16(0u);
    }
    void patch_u32(size_t off, uint32_t v) {
        b[off + 0] = static_cast<uint8_t>(v & 0xFFu);
        b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        b[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        b[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    }
};

static Buf make_utf16_ascii(const char *s, bool nul = true) {
    Buf b;
    b.utf16_ascii(s, nul);
    return b;
}

static Buf make_qual(uint32_t type, const char *name, const Buf &payload) {
    Buf nb = make_utf16_ascii(name, true);
    Buf q;
    q.u32(static_cast<uint32_t>(16 + nb.b.size() + payload.b.size()));
    q.u32(type);
    q.u32(0u);
    q.u32(static_cast<uint32_t>(nb.b.size()));
    q.raw(nb);
    q.raw(payload);
    return q;
}

static Buf make_qual_bool_short(const char *name) {
    Buf empty;
    return make_qual(0x0Bu, name, empty);
}

static Buf make_qual_bool16(const char *name, bool v) {
    Buf p;
    p.u16(v ? 0xFFFFu : 0u);
    return make_qual(0x0Bu, name, p);
}

static Buf make_qual_bool32(const char *name, bool v) {
    Buf p;
    p.u32(v ? 0xFFFFu : 0u);
    return make_qual(0x0Bu, name, p);
}

static Buf make_qual_i32(const char *name, int32_t v) {
    Buf p;
    p.i32(v);
    return make_qual(0x03u, name, p);
}

static Buf make_qual_str(const char *name, const Buf &utf16_val) {
    return make_qual(0x08u, name, utf16_val);
}

static Buf make_qual_str_arr(const char *name, const std::vector<const char *> &items) {
    Buf elems;
    for (const char *s : items)
        elems.utf16_ascii(s, true);
    Buf p;
    p.u32(static_cast<uint32_t>(16 + elems.b.size()));
    p.u32(1u);
    p.u32(static_cast<uint32_t>(items.size()));
    p.u32(static_cast<uint32_t>(4 + elems.b.size()));
    p.raw(elems);
    return make_qual(0x2008u, name, p);
}

static Buf make_qual_i32_arr(const char *name, const std::vector<int32_t> &items) {
    Buf elems;
    for (int32_t v : items)
        elems.i32(v);
    Buf p;
    p.u32(static_cast<uint32_t>(16 + elems.b.size()));
    p.u32(1u);
    p.u32(static_cast<uint32_t>(items.size()));
    p.u32(static_cast<uint32_t>(4 + elems.b.size()));
    p.raw(elems);
    return make_qual(0x2003u, name, p);
}

static Buf make_list(const std::vector<Buf> &items) {
    Buf body;
    for (const auto &it : items)
        body.raw(it);
    Buf l;
    l.u32(static_cast<uint32_t>(8 + body.b.size()));
    l.u32(static_cast<uint32_t>(items.size()));
    l.raw(body);
    return l;
}

static Buf make_class_prop_str(const char *name, const char *val) {
    Buf nb = make_utf16_ascii(name, true);
    Buf vb = make_utf16_ascii(val, true);
    Buf p;
    p.u32(static_cast<uint32_t>(20 + nb.b.size() + vb.b.size()));
    p.u32(0x08u);
    p.u32(0u);
    p.u32(static_cast<uint32_t>(nb.b.size()));
    p.u32(0xFFFFFFFFu);
    p.raw(nb);
    p.raw(vb);
    return p;
}

static Buf make_class_prop_i32(const char *name, int32_t val) {
    Buf nb = make_utf16_ascii(name, true);
    Buf p;
    p.u32(static_cast<uint32_t>(20 + nb.b.size() + 4));
    p.u32(0x03u);
    p.u32(0u);
    p.u32(static_cast<uint32_t>(nb.b.size()));
    p.u32(0xFFFFFFFFu);
    p.raw(nb);
    p.i32(val);
    return p;
}

static Buf make_prop(uint32_t ptype, const char *name, const std::vector<Buf> &quals) {
    Buf nb = make_utf16_ascii(name, true);
    Buf ql = make_list(quals);
    Buf p;
    p.u32(static_cast<uint32_t>(20 + nb.b.size() + ql.b.size()));
    p.u32(ptype);
    p.u32(0u);
    p.u32(0xFFFFFFFFu);
    p.u32(static_cast<uint32_t>(nb.b.size()));
    p.raw(nb);
    p.raw(ql);
    return p;
}

static Buf make_param_block(const std::vector<Buf> &vars) {
    Buf vl = make_list(vars);
    Buf cls_name = make_class_prop_str("__CLASS", "__PARAMETERS");
    Buf data;
    data.raw(vl);
    data.raw(cls_name);
    Buf blk;
    blk.u32(static_cast<uint32_t>(20 + data.b.size()));
    blk.u32(0xFFFFFFFFu);
    blk.u32(0u);
    blk.u32(static_cast<uint32_t>(data.b.size()));
    blk.u32(1u);
    blk.raw(data);
    return blk;
}

static Buf make_method(const char *name, const std::vector<Buf> &pblocks,
                       const std::vector<Buf> &quals) {
    Buf nb = make_utf16_ascii(name, true);
    Buf ql = make_list(quals);
    Buf m;
    if (pblocks.empty()) {
        m.u32(static_cast<uint32_t>(20 + nb.b.size() + ql.b.size()));
        m.u32(0x00u);
        m.u32(0u);
        m.u32(0xFFFFFFFFu);
        m.u32(static_cast<uint32_t>(nb.b.size()));
        m.raw(nb);
        m.raw(ql);
    } else {
        Buf pbody;
        for (const auto &pb : pblocks)
            pbody.raw(pb);
        Buf psec;
        psec.u32(static_cast<uint32_t>(16 + pbody.b.size()));
        psec.u32(1u);
        psec.u32(static_cast<uint32_t>(pblocks.size()));
        psec.u32(static_cast<uint32_t>(4 + pbody.b.size()));
        psec.raw(pbody);

        m.u32(static_cast<uint32_t>(20 + nb.b.size() + psec.b.size() + ql.b.size()));
        m.u32(0x200Du);
        m.u32(0u);
        m.u32(static_cast<uint32_t>(nb.b.size()));
        m.u32(static_cast<uint32_t>(nb.b.size() + psec.b.size()));
        m.raw(nb);
        m.raw(psec);
        m.raw(ql);
    }
    return m;
}

static Buf make_class(bool is_instance, const std::vector<Buf> &quals,
                      const std::vector<Buf> &vars, const std::vector<Buf> &trailing_meta,
                      const std::vector<Buf> &methods) {
    Buf ql = make_list(quals);
    Buf vl = make_list(vars);
    Buf data;
    data.raw(ql);
    data.raw(vl);
    for (const auto &t : trailing_meta)
        data.raw(t);

    Buf ml;
    if (!methods.empty())
        ml = make_list(methods);

    Buf c;
    c.u32(static_cast<uint32_t>(20 + data.b.size() + ml.b.size()));
    c.u32(0u);
    c.u32(static_cast<uint32_t>(ql.b.size()));
    c.u32(static_cast<uint32_t>(data.b.size()));
    c.u32(is_instance ? 1u : 0u);
    c.raw(data);
    c.raw(ml);
    return c;
}

static Buf make_bmf(const std::vector<Buf> &classes,
                    const std::vector<std::pair<uint32_t, uint32_t>> &flavors = {}) {
    Buf body;
    body.u32(1u);
    body.u32(1u);
    body.u32(static_cast<uint32_t>(classes.size()));
    for (const auto &c : classes)
        body.raw(c);

    Buf out;
    out.u32(BMF_MAGIC);
    out.u32(static_cast<uint32_t>(8 + body.b.size()));
    out.raw(body);

    if (!flavors.empty()) {
        out.raw("BMOFQUALFLAVOR11", 16);
        out.u32(static_cast<uint32_t>(flavors.size()));
        for (const auto &fp : flavors) {
            out.u32(fp.first);
            out.u32(fp.second);
        }
    }
    return out;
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

}  // namespace

// ---------------------------------------------------------------------------
// Synthetic tests
// ---------------------------------------------------------------------------

static void test_helpers() {
    CHECK(bmf_ieq("ID", "id"));
    CHECK(bmf_ieq("CIMTYPE", "CimType"));
    CHECK(!bmf_ieq("ID", "idx"));
    CHECK(bmf_iprefix("OBJECT:hpqBDataIn", "object:"));
    CHECK(!bmf_iprefix("obj", "object:"));

    CHECK(std::string(bmf_data_type_name(BmfDataType::Real32)) == "real32");
    CHECK(std::string(bmf_data_type_name(BmfDataType::Real64)) == "real64");
    CHECK(static_cast<uint8_t>(BmfDataType::Real32) == 0x04u);
    CHECK(static_cast<uint8_t>(BmfDataType::Real64) == 0x05u);

    BmfArena arena {};
    bmf_arena_init(&arena, bmf_stdlib_allocator());
    BmfString norm {};
    const char *braced = "{5FB7F034-2C63-45E9-BE91-3D44E2C707E4}";
    CHECK(bmf_normalize_guid(BmfString { braced, static_cast<uint32_t>(strlen(braced)) }, &arena, &norm));
    CHECK(norm.len == 36u && strcmp(norm.ptr, "5fb7f034-2c63-45e9-be91-3d44e2c707e4") == 0);
    const char *bad = "{5FB7F034-2C63-45E9-BE91-ZZZZZZZZZZZZ}";
    CHECK(!bmf_normalize_guid(BmfString { bad, static_cast<uint32_t>(strlen(bad)) }, &arena, &norm));
    bmf_arena_destroy(&arena);
}

static void test_rich_synthetic_bmf() {
    // 3-byte UTF-16 BMP characters (U+4E2D '中', U+20AC '€') + surrogate pair (U+1F600 😀).
    Buf utf16_rich;
    utf16_rich.u16(0x4E2Du);
    utf16_rich.u16(0x20ACu);
    utf16_rich.u16(0xD83Du);
    utf16_rich.u16(0xDE00u);
    utf16_rich.u16(0u);

    // Build two duplicate __Namespace instances to verify preservation.
    Buf ns1 = make_class(true, {}, {
        make_class_prop_str("Name", "dcim"),
        make_class_prop_str("__NAMESPACE", "\\\\.\\root"),
        make_class_prop_str("__CLASS", "__Namespace"),
    }, {}, {});
    Buf ns2 = make_class(true, {}, {
        make_class_prop_str("Name", "sysman"),
        make_class_prop_str("__NAMESPACE", "\\\\.\\root\\dcim"),
        make_class_prop_str("__CLASS", "__Namespace"),
    }, {}, {});

    // Class with all bool encodings, UTF-16 rich text, ValueMap/Values (int & str),
    // object array with MAX, Values-only, ValueMap-only, unknown array qualifier,
    // and method with lowercase "id"/"in"/"out"/"cimtype"/"returnvalue" (PR #5).
    Buf q_short = make_qual_bool_short("WMI");
    Buf q_guid = make_qual_str("Guid", make_utf16_ascii("{5FB7F034-2C63-45E9-BE91-3D44E2C707E4}"));
    Buf q_desc = make_qual_str("Description", utf16_rich);
    Buf q_b16 = make_qual_bool16("Dynamic", false);
    Buf q_b32 = make_qual_bool32("Abstract", true);

    Buf p_buf = make_prop(0x200Du, "Payload", {
        make_qual_str("cimtype", make_utf16_ascii("object:Foo")),
        make_qual_i32("max", 4),
    });
    Buf p_intmap = make_prop(0x03u, "IntEnum", {
        make_qual_i32_arr("ValueMap", { 0, -2147483647 }),
        make_qual_str_arr("Values", { "Zero", "Min" }),
    });
    Buf p_valonly = make_prop(0x03u, "ValsOnly", {
        make_qual_str_arr("Values", { "A", "B" }),
    });
    Buf p_maponly = make_prop(0x08u, "MapOnly", {
        make_qual_str_arr("ValueMap", { "x", "y" }),
    });
    Buf p_customarr = make_prop(0x08u, "CustomArr", {
        make_qual_str_arr("CustomTags", { "one", "two" }),
    });

    // Lowercase PR #5 qualifiers + ReturnValue + shared InOut param across two blocks
    Buf in_blk = make_param_block({
        make_prop(0x13u, "Arg", {
            make_qual_bool_short("in"),
            make_qual_i32("id", 0),
            make_qual_str("cimtype", make_utf16_ascii("uint32")),
        }),
    });
    Buf out_blk = make_param_block({
        make_prop(0x13u, "Arg", {
            make_qual_bool_short("OUT"),
            make_qual_i32("ID", 0),
            make_qual_str("CIMTYPE", make_utf16_ascii("UInt32")),
        }),
        make_prop(0x03u, "returnvalue", {
            make_qual_str("cimtype", make_utf16_ascii("sint32")),
        }),
    });
    Buf meth = make_method("DoWork", { in_blk, out_blk }, {
        make_qual_i32("WmiMethodId", 1),
        make_qual_bool_short("Implemented"),
    });

    Buf cls = make_class(false,
                         { q_short, q_guid, q_desc, q_b16, q_b32 },
                         { p_buf, p_intmap, p_valonly, p_maponly, p_customarr },
                         {
                             make_class_prop_str("__CLASS", "TestClass"),
                             make_class_prop_str("__SUPERCLASS", "BaseClass"),
                             make_class_prop_str("__NAMESPACE", "\\\\.\\root\\wmi"),
                             make_class_prop_i32("__CLASSFLAGS", 64),
                         },
                         { meth });

    // Compute exact offset of q_short:
    //   file hdr (8) + root hdr (12) + ns1 + ns2 + cls hdr (20) + qlist hdr (8)
    const uint32_t q_short_off = static_cast<uint32_t>(8 + 12 + ns1.b.size() + ns2.b.size() + 20 + 8);
    const uint32_t all_flavors = BMF_FLAVOR_TO_INSTANCE | BMF_FLAVOR_TO_SUBCLASS |
                                 BMF_FLAVOR_DISABLE_OVERRIDE | BMF_FLAVOR_AMENDED;
    Buf bmf = make_bmf({ ns1, ns2, cls }, { { q_short_off, all_flavors } });

    BmfArena arena {};
    bmf_arena_init(&arena, bmf_stdlib_allocator());
    BmfDocument doc {};
    BmfParseResult res = bmf_parse(bmf.b.data(), bmf.b.size(), &arena, &doc);
    CHECK(res.status == BmfStatus::Ok);
    CHECK(doc.object_count == 3u);
    CHECK(doc.flavor_entry_count == 1u);
    CHECK(doc.unmatched_flavors == 0u);
    CHECK(doc.unknown_flavor_bits == 0u);

    // Duplicate __Namespace instances preserved in order
    CHECK(doc.objects[0].is_instance);
    CHECK(strcmp(doc.objects[0].name.ptr, "__Namespace") == 0);
    CHECK(strcmp(doc.objects[0].properties[0].default_value.str.ptr, "dcim") == 0);
    CHECK(doc.objects[1].is_instance);
    CHECK(strcmp(doc.objects[1].name.ptr, "__Namespace") == 0);
    CHECK(strcmp(doc.objects[1].properties[0].default_value.str.ptr, "sysman") == 0);

    // Class metadata (including trailing class properties)
    const BmfClass &c = doc.objects[2];
    CHECK(!c.is_instance);
    CHECK(strcmp(c.name.ptr, "TestClass") == 0);
    CHECK(strcmp(c.superclass.ptr, "BaseClass") == 0);
    CHECK(c.has_class_flags && c.class_flags == 64);
    CHECK(strcmp(c.guid.ptr, "5fb7f034-2c63-45e9-be91-3d44e2c707e4") == 0);

    // Qualifiers: flavors, short bool, bool16, bool32, 3-byte UTF-16 + surrogate pair
    CHECK(c.qualifier_count == 5u);
    CHECK(c.qualifiers[0].value.kind == BmfValueKind::Boolean && c.qualifiers[0].value.b);
    CHECK(c.qualifiers[0].flavor == all_flavors);
    CHECK(strcmp(c.qualifiers[2].value.str.ptr, "\xE4\xB8\xAD\xE2\x82\xAC\xF0\x9F\x98\x80") == 0);
    CHECK(c.qualifiers[3].value.kind == BmfValueKind::Boolean && !c.qualifiers[3].value.b);
    CHECK(c.qualifiers[4].value.kind == BmfValueKind::Boolean && c.qualifiers[4].value.b);

    // Properties: object array + MAX, int/string ValueMap arrays
    CHECK(c.property_count == 5u);
    CHECK(c.properties[0].type == BmfDataType::Object && c.properties[0].is_array);
    CHECK(strcmp(c.properties[0].object_type.ptr, "Foo") == 0);
    CHECK(c.properties[0].has_array_max && c.properties[0].array_max == 4);
    CHECK(c.properties[1].qualifiers[0].value.kind == BmfValueKind::Sint32Array);
    CHECK(c.properties[1].qualifiers[0].value.i32_arr[1] == -2147483647);
    CHECK(c.properties[4].qualifiers[0].value.kind == BmfValueKind::StringArray);

    // Method merged by lowercase "id" with InOut direction and lowercase "returnvalue"
    CHECK(c.method_count == 1u);
    const BmfMethod &m = c.methods[0];
    CHECK(m.params_merged_by_id);
    CHECK(m.param_count == 1u);
    CHECK(m.params[0].id == 0);
    CHECK(m.params[0].direction == BmfParamDirection::InOut);
    CHECK(m.has_return_value);
    CHECK(m.return_value.type == BmfDataType::Sint32);

    // Verify AST emitter produces non-empty JSON containing expected keys.
    std::string ast = bmf_emit_ast_json(doc);
    CHECK(ast.find("\"TestClass\"") != std::string::npos);
    CHECK(ast.find("\"ToInstance\"") != std::string::npos);
    CHECK(ast.find("\"Amended\"") != std::string::npos);
    CHECK(ast.find("\"in_out\"") != std::string::npos);

    bmf_arena_destroy(&arena);
}

static void test_malformed_inputs() {
    BmfArena arena {};
    BmfDocument doc {};
    BmfParseResult res {};

    // Truncated / bad magic
    {
        uint8_t tiny[16] = {};
        bmf_arena_init(&arena, bmf_stdlib_allocator());
        res = bmf_parse(tiny, sizeof(tiny), &arena, &doc);
        CHECK(res.status == BmfStatus::Truncated);
        bmf_arena_destroy(&arena);
    }

    // first_len < 20
    {
        Buf b;
        b.u32(BMF_MAGIC);
        b.u32(12u);
        b.u32(1u);
        b.u32(1u);
        b.u32(0u);
        bmf_arena_init(&arena, bmf_stdlib_allocator());
        res = bmf_parse(b.b.data(), b.b.size(), &arena, &doc);
        CHECK(res.status == BmfStatus::InvalidHeader);
        bmf_arena_destroy(&arena);
    }

    // first_len > size
    {
        Buf b;
        b.u32(BMF_MAGIC);
        b.u32(999u);
        b.u32(1u);
        b.u32(1u);
        b.u32(0u);
        bmf_arena_init(&arena, bmf_stdlib_allocator());
        res = bmf_parse(b.b.data(), b.b.size(), &arena, &doc);
        CHECK(res.status == BmfStatus::Truncated);
        bmf_arena_destroy(&arena);
    }

    // Huge class_count
    {
        Buf b;
        b.u32(BMF_MAGIC);
        b.u32(20u);
        b.u32(1u);
        b.u32(1u);
        b.u32(0xFFFFFFFFu);
        bmf_arena_init(&arena, bmf_stdlib_allocator());
        res = bmf_parse(b.b.data(), b.b.size(), &arena, &doc);
        CHECK(res.status == BmfStatus::InvalidFormat);
        bmf_arena_destroy(&arena);
    }

    // Zero-length class record
    {
        Buf b;
        b.u32(BMF_MAGIC);
        b.u32(28u);
        b.u32(1u);
        b.u32(1u);
        b.u32(1u);
        b.u32(0u);
        b.u32(0u);
        bmf_arena_init(&arena, bmf_stdlib_allocator());
        res = bmf_parse(b.b.data(), b.b.size(), &arena, &doc);
        CHECK(res.status == BmfStatus::Truncated);
        bmf_arena_destroy(&arena);
    }

    // Odd-byte UTF-16 string in qualifier
    {
        Buf bad_str;
        bad_str.b.push_back('A');
        bad_str.b.push_back(0);
        bad_str.b.push_back('B');  // odd byte!
        Buf q = make_qual(0x08u, "Bad", bad_str);
        Buf cls = make_class(false, { q }, {}, {}, {});
        Buf bmf = make_bmf({ cls });
        bmf_arena_init(&arena, bmf_stdlib_allocator());
        res = bmf_parse(bmf.b.data(), bmf.b.size(), &arena, &doc);
        CHECK(res.status == BmfStatus::InvalidUtf16);
        bmf_arena_destroy(&arena);
    }

    // Flavor offset == 0 and out-of-range
    {
        Buf empty_cls = make_class(false, {}, {}, {}, {});
        Buf b0 = make_bmf({ empty_cls }, { { 0u, 1u } });
        bmf_arena_init(&arena, bmf_stdlib_allocator());
        res = bmf_parse(b0.b.data(), b0.b.size(), &arena, &doc);
        CHECK(res.status == BmfStatus::InvalidOffset);
        bmf_arena_destroy(&arena);

        Buf b1 = make_bmf({ empty_cls }, { { 9999u, 1u } });
        bmf_arena_init(&arena, bmf_stdlib_allocator());
        res = bmf_parse(b1.b.data(), b1.b.size(), &arena, &doc);
        CHECK(res.status == BmfStatus::InvalidOffset);
        bmf_arena_destroy(&arena);

        // In-range offset that does not land on any qualifier -> unmatched_flavors == 1
        Buf b2 = make_bmf({ empty_cls }, { { 8u, 1u } });
        bmf_arena_init(&arena, bmf_stdlib_allocator());
        res = bmf_parse(b2.b.data(), b2.b.size(), &arena, &doc);
        CHECK(res.status == BmfStatus::Ok);
        CHECK(doc.unmatched_flavors == 1u);
        bmf_arena_destroy(&arena);
    }

    // Arena exhaustion returns OutOfMemory cleanly
    {
        Buf cls = make_class(false, { make_qual_str("Desc", make_utf16_ascii("hello world")) }, {}, {}, {});
        Buf bmf = make_bmf({ cls });
        bmf_arena_init(&arena, bmf_stdlib_allocator(), 64u, 64u);
        res = bmf_parse(bmf.b.data(), bmf.b.size(), &arena, &doc);
        CHECK(res.status == BmfStatus::OutOfMemory);
        bmf_arena_destroy(&arena);
    }
}

static int dump_file_mode(const char *mode, const char *path) {
    size_t raw_len = 0;
    uint8_t *raw = read_file_exact(path, &raw_len);
    if (!raw) return 1;

    BmfHeaderInfo info {};
    BmfStatus st = bmf_probe(raw, raw_len, &info);
    if (st != BmfStatus::Ok) {
        fprintf(stderr, "probe failed for '%s': %s\n", path, bmf_status_str(st));
        free(raw);
        return 1;
    }

    uint8_t *dec = static_cast<uint8_t *>(malloc(info.decompressed_size));
    if (!dec) {
        free(raw);
        return 1;
    }
    size_t dec_len = 0;
    st = bmf_decompress_into(raw, raw_len, dec, info.decompressed_size, &dec_len);
    free(raw);
    if (st != BmfStatus::Ok) {
        fprintf(stderr, "decompress failed for '%s': %s\n", path, bmf_status_str(st));
        free(dec);
        return 1;
    }

    BmfArena arena {};
    bmf_arena_init(&arena, bmf_stdlib_allocator());
    BmfDocument doc {};
    BmfParseResult res = bmf_parse(dec, dec_len, &arena, &doc);
    free(dec);
    if (res.status != BmfStatus::Ok) {
        fprintf(stderr, "parse failed for '%s' at offset %u: %s (%s)\n",
                path, res.error_offset, bmf_status_str(res.status),
                res.error_msg ? res.error_msg : "");
        bmf_arena_destroy(&arena);
        return 1;
    }

    std::string out;
    if (strcmp(mode, "--ast") == 0)
        out = bmf_emit_ast_json(doc);
    else if (strcmp(mode, "--mof") == 0)
        out = bmf_emit_mof(doc, BmfMofOptions { false });
    else
        out = bmf_emit_mof(doc, BmfMofOptions { true });
    fwrite(out.data(), 1, out.size(), stdout);
    bmf_arena_destroy(&arena);
    return 0;
}

static void test_arena_exact_chunk_size() {
    struct Recorder {
        std::vector<size_t> alloc_sizes;
        std::vector<size_t> free_sizes;
    } rec;

    BmfAllocator allocator {
        [](size_t bytes, void *ctx) -> void * {
            static_cast<Recorder *>(ctx)->alloc_sizes.push_back(bytes);
            return std::malloc(bytes);
        },
        [](void *ptr, size_t bytes, void *ctx) {
            static_cast<Recorder *>(ctx)->free_sizes.push_back(bytes);
            std::free(ptr);
        },
        &rec,
    };

    BmfArena arena {};
    bmf_arena_init(&arena, allocator, 65536u, 4096u);
    void *p1 = bmf_arena_alloc(&arena, 64u);
    CHECK(p1 != nullptr);
    CHECK(rec.alloc_sizes.size() == 1u);
    CHECK(rec.alloc_sizes[0] == 4096u);

    // Force a second normal chunk allocation.
    void *p2 = bmf_arena_alloc(&arena, 3000u);
    void *p3 = bmf_arena_alloc(&arena, 2000u);
    CHECK(p2 != nullptr && p3 != nullptr);
    CHECK(rec.alloc_sizes.size() == 2u);
    CHECK(rec.alloc_sizes[1] == 4096u);

    bmf_arena_destroy(&arena);
    CHECK(rec.free_sizes.size() == 2u);
    CHECK(rec.free_sizes[0] == 4096u);
    CHECK(rec.free_sizes[1] == 4096u);
}

int main(int argc, char *argv[]) {
    if (argc == 3 && (strcmp(argv[1], "--ast") == 0 ||
                      strcmp(argv[1], "--mof") == 0 ||
                      strcmp(argv[1], "--mof-compat") == 0)) {
        return dump_file_mode(argv[1], argv[2]);
    }

    if (argc != 1) {
        fprintf(stderr, "Usage:\n  %s\n  %s <--ast|--mof|--mof-compat> <file.bmf|.bin>\n",
                argv[0], argv[0]);
        return 1;
    }

    test_helpers();
    test_arena_exact_chunk_size();
    test_rich_synthetic_bmf();
    test_malformed_inputs();

    if (g_failures != 0) {
        fprintf(stderr, "FAILED: %d check(s)\n", g_failures);
        return 1;
    }
    printf("PASS: all synthetic core tests passed\n");
    return 0;
}
