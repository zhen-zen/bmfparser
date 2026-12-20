//  SPDX-License-Identifier: GPL-2.0-only
//
//  bmf_emit_ast.cpp
//  bmfparser
//
//  Lossless 1:1 JSON emitter for BmfDocument + stdlib allocator helper.

#include "bmfparser/bmf_emit.hpp"

#include <cstdio>
#include <cstdlib>

static void *stdlib_alloc(size_t bytes, void * /*ctx*/) {
    return malloc(bytes);
}

static void stdlib_free(void *ptr, size_t /*bytes*/, void * /*ctx*/) {
    free(ptr);
}

BmfAllocator bmf_stdlib_allocator() {
    return BmfAllocator { stdlib_alloc, stdlib_free, nullptr };
}

namespace {

class JsonWriter {
public:
    explicit JsonWriter(int indent_step) : step_(indent_step > 0 ? indent_step : 2) {}

    std::string str() const { return out_; }

    void raw(const char *s) { out_ += s; }
    void raw(char c) { out_ += c; }

    void pad(int depth) {
        out_.append(static_cast<size_t>(depth * step_), ' ');
    }

    void string(const char *s, size_t len) {
        out_ += '"';
        for (size_t i = 0; i < len; ++i) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            switch (c) {
                case '"':  out_ += "\\\""; break;
                case '\\': out_ += "\\\\"; break;
                case '\b': out_ += "\\b";  break;
                case '\f': out_ += "\\f";  break;
                case '\n': out_ += "\\n";  break;
                case '\r': out_ += "\\r";  break;
                case '\t': out_ += "\\t";  break;
                default:
                    if (c < 0x20u) {
                        char buf[8];
                        snprintf(buf, sizeof(buf), "\\u%04x", c);
                        out_ += buf;
                    } else {
                        out_ += static_cast<char>(c);
                    }
                    break;
            }
        }
        out_ += '"';
    }

    void bmf_string(const BmfString &s) {
        if (!s.ptr) {
            out_ += "null";
            return;
        }
        string(s.ptr, s.len);
    }

    void hex_bytes(const BmfBytes &b) {
        static const char kHex[] = "0123456789abcdef";
        out_ += '"';
        for (uint32_t i = 0; i < b.len; ++i) {
            out_ += kHex[(b.ptr[i] >> 4) & 0x0Fu];
            out_ += kHex[b.ptr[i] & 0x0Fu];
        }
        out_ += '"';
    }

    void key(const char *k, int depth) {
        pad(depth);
        out_ += '"';
        out_ += k;
        out_ += "\": ";
    }

    void i32(int32_t v) { out_ += std::to_string(v); }
    void u32(uint32_t v) { out_ += std::to_string(v); }
    void boolean(bool v) { out_ += (v ? "true" : "false"); }

private:
    std::string out_;
    int         step_;
};

static const char *direction_str(BmfParamDirection d) {
    switch (d) {
        case BmfParamDirection::In:      return "in";
        case BmfParamDirection::Out:     return "out";
        case BmfParamDirection::InOut:   return "in_out";
        case BmfParamDirection::Unknown: break;
    }
    return "unknown";
}

static void emit_value(JsonWriter &w, const BmfValue &v) {
    switch (v.kind) {
        case BmfValueKind::Empty:
            w.raw("null");
            break;
        case BmfValueKind::Boolean:
            w.boolean(v.b);
            break;
        case BmfValueKind::Sint32:
            w.i32(v.i32);
            break;
        case BmfValueKind::String:
            w.bmf_string(v.str);
            break;
        case BmfValueKind::BooleanArray:
            w.raw('[');
            for (uint32_t i = 0; i < v.count; ++i) {
                if (i > 0) w.raw(", ");
                w.boolean(v.b_arr[i]);
            }
            w.raw(']');
            break;
        case BmfValueKind::Sint32Array:
            w.raw('[');
            for (uint32_t i = 0; i < v.count; ++i) {
                if (i > 0) w.raw(", ");
                w.i32(v.i32_arr[i]);
            }
            w.raw(']');
            break;
        case BmfValueKind::StringArray:
            w.raw('[');
            for (uint32_t i = 0; i < v.count; ++i) {
                if (i > 0) w.raw(", ");
                w.bmf_string(v.str_arr[i]);
            }
            w.raw(']');
            break;
        case BmfValueKind::RawBytes:
            w.hex_bytes(v.raw);
            break;
    }
}

static void emit_flavors(JsonWriter &w, uint32_t flavor) {
    w.raw('[');
    bool first = true;
    auto push = [&](const char *name) {
        if (!first) w.raw(", ");
        first = false;
        w.raw('"');
        w.raw(name);
        w.raw('"');
    };
    if (flavor & BMF_FLAVOR_TO_INSTANCE)      push("ToInstance");
    if (flavor & BMF_FLAVOR_TO_SUBCLASS)      push("ToSubclass");
    if (flavor & BMF_FLAVOR_DISABLE_OVERRIDE) push("DisableOverride");
    if (flavor & BMF_FLAVOR_AMENDED)          push("Amended");
    w.raw(']');
}

static void emit_qualifiers(JsonWriter &w, const BmfQualifier *quals,
                            uint32_t count, int depth) {
    if (count == 0) {
        w.raw("[]");
        return;
    }
    w.raw("[\n");
    for (uint32_t i = 0; i < count; ++i) {
        const BmfQualifier &q = quals[i];
        w.pad(depth + 1);
        w.raw("{\n");
        w.key("name", depth + 2);
        w.bmf_string(q.name);
        w.raw(",\n");
        w.key("type", depth + 2);
        w.raw('"');
        w.raw(bmf_data_type_name(q.value.data_type));
        w.raw("\",\n");
        w.key("is_array", depth + 2);
        w.boolean(q.value.is_array);
        w.raw(",\n");
        w.key("value", depth + 2);
        emit_value(w, q.value);
        w.raw(",\n");
        w.key("flavors", depth + 2);
        emit_flavors(w, q.flavor);
        w.raw(",\n");
        w.key("flavor_raw", depth + 2);
        w.u32(q.flavor);
        w.raw(",\n");
        w.key("source_offset", depth + 2);
        w.u32(q.source_offset);
        w.raw('\n');
        w.pad(depth + 1);
        w.raw((i + 1 < count) ? "},\n" : "}\n");
    }
    w.pad(depth);
    w.raw(']');
}

static void emit_property_fields(JsonWriter &w, const BmfProperty &p, int depth) {
    w.key("name", depth);
    w.bmf_string(p.name);
    w.raw(",\n");
    w.key("type", depth);
    w.raw('"');
    w.raw(bmf_data_type_name(p.type));
    w.raw("\",\n");
    w.key("is_array", depth);
    w.boolean(p.is_array);
    if (!p.object_type.empty()) {
        w.raw(",\n");
        w.key("object_type", depth);
        w.bmf_string(p.object_type);
    }
    if (p.has_array_max) {
        w.raw(",\n");
        w.key("array_max", depth);
        w.i32(p.array_max);
    }
    if (p.has_default) {
        w.raw(",\n");
        w.key("default_value", depth);
        emit_value(w, p.default_value);
    }
    w.raw(",\n");
    w.key("qualifiers", depth);
    emit_qualifiers(w, p.qualifiers, p.qualifier_count, depth);
    w.raw('\n');
}

static void emit_method(JsonWriter &w, const BmfMethod &m, int depth) {
    w.pad(depth);
    w.raw("{\n");
    w.key("name", depth + 1);
    w.bmf_string(m.name);
    w.raw(",\n");
    w.key("qualifiers", depth + 1);
    emit_qualifiers(w, m.qualifiers, m.qualifier_count, depth + 1);
    w.raw(",\n");
    w.key("params_merged_by_id", depth + 1);
    w.boolean(m.params_merged_by_id);
    w.raw(",\n");
    w.key("return_value", depth + 1);
    if (m.has_return_value) {
        w.raw("{\n");
        emit_property_fields(w, m.return_value, depth + 2);
        w.pad(depth + 1);
        w.raw("},\n");
    } else {
        w.raw("null,\n");
    }
    w.key("parameters", depth + 1);
    if (m.param_count == 0) {
        w.raw("[]\n");
    } else {
        w.raw("[\n");
        for (uint32_t i = 0; i < m.param_count; ++i) {
            const BmfMethodParam &mp = m.params[i];
            w.pad(depth + 2);
            w.raw("{\n");
            w.key("id", depth + 3);
            w.i32(mp.id);
            w.raw(",\n");
            w.key("direction", depth + 3);
            w.raw('"');
            w.raw(direction_str(mp.direction));
            w.raw("\",\n");
            emit_property_fields(w, mp.prop, depth + 3);
            w.pad(depth + 2);
            w.raw((i + 1 < m.param_count) ? "},\n" : "}\n");
        }
        w.pad(depth + 1);
        w.raw("]\n");
    }
    w.pad(depth);
    w.raw('}');
}

static void emit_class(JsonWriter &w, const BmfClass &c, int depth) {
    w.pad(depth);
    w.raw("{\n");
    w.key("is_instance", depth + 1);
    w.boolean(c.is_instance);
    w.raw(",\n");
    w.key("name", depth + 1);
    w.bmf_string(c.name);
    w.raw(",\n");
    w.key("superclass", depth + 1);
    w.bmf_string(c.superclass);
    w.raw(",\n");
    w.key("namespace", depth + 1);
    w.bmf_string(c.ns);
    w.raw(",\n");
    w.key("class_flags", depth + 1);
    if (c.has_class_flags) w.i32(c.class_flags);
    else w.raw("null");
    w.raw(",\n");
    w.key("guid", depth + 1);
    w.bmf_string(c.guid);
    w.raw(",\n");
    w.key("qualifiers", depth + 1);
    emit_qualifiers(w, c.qualifiers, c.qualifier_count, depth + 1);
    w.raw(",\n");

    w.key("properties", depth + 1);
    if (c.property_count == 0) {
        w.raw("[],\n");
    } else {
        w.raw("[\n");
        for (uint32_t i = 0; i < c.property_count; ++i) {
            w.pad(depth + 2);
            w.raw("{\n");
            emit_property_fields(w, c.properties[i], depth + 3);
            w.pad(depth + 2);
            w.raw((i + 1 < c.property_count) ? "},\n" : "}\n");
        }
        w.pad(depth + 1);
        w.raw("],\n");
    }

    w.key("methods", depth + 1);
    if (c.method_count == 0) {
        w.raw("[]\n");
    } else {
        w.raw("[\n");
        for (uint32_t i = 0; i < c.method_count; ++i) {
            emit_method(w, c.methods[i], depth + 2);
            w.raw((i + 1 < c.method_count) ? ",\n" : "\n");
        }
        w.pad(depth + 1);
        w.raw("]\n");
    }

    w.pad(depth);
    w.raw('}');
}

}  // namespace

std::string bmf_emit_ast_json(const BmfDocument &doc, int indent_step) {
    JsonWriter w(indent_step);
    w.raw("{\n");
    w.key("flavor_entry_count", 1);
    w.u32(doc.flavor_entry_count);
    w.raw(",\n");
    w.key("unmatched_flavors", 1);
    w.u32(doc.unmatched_flavors);
    w.raw(",\n");
    w.key("unknown_flavor_bits", 1);
    w.u32(doc.unknown_flavor_bits);
    w.raw(",\n");
    w.key("objects", 1);
    if (doc.object_count == 0) {
        w.raw("[]\n");
    } else {
        w.raw("[\n");
        for (uint32_t i = 0; i < doc.object_count; ++i) {
            emit_class(w, doc.objects[i], 2);
            w.raw((i + 1 < doc.object_count) ? ",\n" : "\n");
        }
        w.pad(1);
        w.raw("]\n");
    }
    w.raw("}\n");
    return w.str();
}
