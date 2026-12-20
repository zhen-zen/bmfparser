//  SPDX-License-Identifier: GPL-2.0-only
//
//  bmf_emit_json.cpp
//  bmfparser
//
//  Compact IORegistry-aligned JSON emitter (1B layout) over BmfDocument.

#include "bmfparser/bmf_emit.hpp"
#include "json_writer.hpp"

#include <map>
#include <string>

namespace {

using bmf_internal::JsonWriter;
using bmf_internal::ObjSep;

static std::string format_compact_type(const BmfProperty &p) {
    std::string t;
    if (p.type == BmfDataType::Object && !p.object_type.empty()) {
        t = "object:";
        t.append(p.object_type.ptr, p.object_type.len);
    } else {
        t = bmf_data_type_name(p.type);
    }
    if (p.is_array) {
        t += '[';
        if (p.has_array_max)
            t += std::to_string(p.array_max);
        t += ']';
    }
    return t;
}

static const char *compact_direction(BmfParamDirection d) {
    switch (d) {
        case BmfParamDirection::In:      return "in";
        case BmfParamDirection::Out:     return "out";
        case BmfParamDirection::InOut:   return "in, out";
        case BmfParamDirection::Unknown: break;
    }
    return "unknown";
}

static bool is_array_stringifiable(const BmfValue &v) {
    return v.kind == BmfValueKind::StringArray || v.kind == BmfValueKind::Sint32Array;
}

static std::string array_elem_key(const BmfValue &v, uint32_t i) {
    if (v.kind == BmfValueKind::Sint32Array)
        return std::to_string(v.i32_arr[i]);
    const BmfString &s = v.str_arr[i];
    return s.ptr ? std::string(s.ptr, s.len) : std::string();
}

static void emit_flat_qualifiers(JsonWriter &w,
                                 ObjSep &sep,
                                 const BmfQualifier *quals,
                                 uint32_t count,
                                 int depth,
                                 bool skip_cimtype,
                                 bool skip_array_max,
                                 bool skip_param_meta) {
    int vm_idx = -1;
    int val_idx = -1;
    for (uint32_t i = 0; i < count; ++i) {
        const BmfQualifier &q = quals[i];
        if (!q.name.ptr) continue;
        if (bmf_ieq(q.name.ptr, "ValueMap") && is_array_stringifiable(q.value))
            vm_idx = static_cast<int>(i);
        else if (bmf_ieq(q.name.ptr, "Values") && q.value.kind == BmfValueKind::StringArray)
            val_idx = static_cast<int>(i);
    }

    const bool zip_valuemap = (vm_idx >= 0 && val_idx >= 0 &&
                               quals[vm_idx].value.count == quals[val_idx].value.count);

    for (uint32_t i = 0; i < count; ++i) {
        const BmfQualifier &q = quals[i];
        if (!q.name.ptr) continue;
        if (skip_cimtype && q.value.kind == BmfValueKind::String && bmf_ieq(q.name.ptr, "CIMTYPE"))
            continue;
        if (skip_array_max && q.value.kind == BmfValueKind::Sint32 && bmf_ieq(q.name.ptr, "MAX"))
            continue;
        if (skip_param_meta) {
            if (q.value.kind == BmfValueKind::Sint32 && bmf_ieq(q.name.ptr, "ID"))
                continue;
            if (q.value.kind == BmfValueKind::Boolean &&
                (bmf_ieq(q.name.ptr, "in") || bmf_ieq(q.name.ptr, "out")))
                continue;
        }
        if (zip_valuemap && static_cast<int>(i) == vm_idx)
            continue;

        if (zip_valuemap && static_cast<int>(i) == val_idx) {
            sep.next();
            w.key("Values", depth);
            const BmfValue &codes = quals[vm_idx].value;
            const BmfValue &labels = quals[val_idx].value;
            if (codes.count == 0) {
                w.raw("{}");
            } else {
                w.raw("{\n");
                for (uint32_t k = 0; k < codes.count; ++k) {
                    w.key(array_elem_key(codes, k), depth + 1);
                    w.quoted(labels.str_arr[k]);
                    w.raw((k + 1 < codes.count) ? ",\n" : "\n");
                }
                w.pad(depth);
                w.raw('}');
            }
            continue;
        }

        sep.next();
        w.key(q.name, depth);
        w.value(q.value);
    }
}

static bool has_visible_qualifiers(const BmfQualifier *quals, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) {
        if (quals[i].name.ptr)
            return true;
    }
    return false;
}

static void emit_property_body(JsonWriter &w, const BmfProperty &p, int depth,
                               const char *name_field,
                               const char *dir_field,
                               bool emit_id, int32_t id,
                               bool skip_param_meta) {
    ObjSep sep { w };
    if (name_field) {
        sep.next();
        w.key("name", depth);
        w.quoted(name_field, std::strlen(name_field));
    }
    if (emit_id) {
        sep.next();
        w.key("id", depth);
        w.i32(id);
    }
    if (dir_field) {
        sep.next();
        w.key("direction", depth);
        w.quoted(dir_field, std::strlen(dir_field));
    }
    sep.next();
    w.key("type", depth);
    w.quoted(format_compact_type(p));
    if (p.has_default) {
        sep.next();
        w.key("default", depth);
        w.value(p.default_value);
    }
    emit_flat_qualifiers(w, sep, p.qualifiers, p.qualifier_count, depth,
                         /*skip_cimtype=*/true,
                         /*skip_array_max=*/(p.is_array && p.has_array_max),
                         skip_param_meta);
    w.raw('\n');
}

static void emit_instance(JsonWriter &w, const BmfClass &c, int depth) {
    w.pad(depth);
    w.raw("{\n");
    ObjSep sep { w };
    if (!c.name.empty()) {
        sep.next();
        w.key("__CLASS", depth + 1);
        w.quoted(c.name);
    }
    if (!c.ns.empty()) {
        sep.next();
        w.key("__NAMESPACE", depth + 1);
        w.quoted(c.ns);
    }
    if (!c.superclass.empty()) {
        sep.next();
        w.key("__SUPERCLASS", depth + 1);
        w.quoted(c.superclass);
    }
    if (c.has_class_flags) {
        sep.next();
        w.key("__CLASSFLAGS", depth + 1);
        w.i32(c.class_flags);
    }
    if (has_visible_qualifiers(c.qualifiers, c.qualifier_count)) {
        sep.next();
        w.key("qualifiers", depth + 1);
        w.raw("{\n");
        ObjSep qsep { w };
        emit_flat_qualifiers(w, qsep, c.qualifiers, c.qualifier_count, depth + 2,
                             false, false, false);
        w.raw('\n');
        w.pad(depth + 1);
        w.raw('}');
    }
    for (uint32_t i = 0; i < c.property_count; ++i) {
        const BmfProperty &p = c.properties[i];
        sep.next();
        w.key(p.name, depth + 1);
        if (p.has_default)
            w.value(p.default_value);
        else
            w.raw("null");
    }
    w.raw('\n');
    w.pad(depth);
    w.raw('}');
}

static void emit_class(JsonWriter &w, const BmfClass &c, int depth) {
    w.pad(depth);
    w.raw("{\n");
    ObjSep sep { w };
    if (!c.name.empty()) {
        sep.next();
        w.key("__CLASS", depth + 1);
        w.quoted(c.name);
    }
    if (!c.ns.empty()) {
        sep.next();
        w.key("__NAMESPACE", depth + 1);
        w.quoted(c.ns);
    }
    if (!c.superclass.empty()) {
        sep.next();
        w.key("__SUPERCLASS", depth + 1);
        w.quoted(c.superclass);
    }
    if (c.has_class_flags) {
        sep.next();
        w.key("__CLASSFLAGS", depth + 1);
        w.i32(c.class_flags);
    }
    if (!c.guid.empty()) {
        sep.next();
        w.key("GUID", depth + 1);
        w.quoted(c.guid);
    }
    if (has_visible_qualifiers(c.qualifiers, c.qualifier_count)) {
        sep.next();
        w.key("qualifiers", depth + 1);
        w.raw("{\n");
        ObjSep qsep { w };
        emit_flat_qualifiers(w, qsep, c.qualifiers, c.qualifier_count, depth + 2,
                             false, false, false);
        w.raw('\n');
        w.pad(depth + 1);
        w.raw('}');
    }
    if (c.property_count > 0) {
        sep.next();
        w.key("properties", depth + 1);
        w.raw("{\n");
        for (uint32_t i = 0; i < c.property_count; ++i) {
            w.key(c.properties[i].name, depth + 2);
            w.raw("{\n");
            emit_property_body(w, c.properties[i], depth + 3,
                               nullptr, nullptr, false, -1, false);
            w.pad(depth + 2);
            w.raw((i + 1 < c.property_count) ? "},\n" : "}\n");
        }
        w.pad(depth + 1);
        w.raw('}');
    }
    if (c.method_count > 0) {
        sep.next();
        w.key("methods", depth + 1);
        w.raw("{\n");
        for (uint32_t i = 0; i < c.method_count; ++i) {
            const BmfMethod &m = c.methods[i];
            w.key(m.name, depth + 2);
            w.raw("{\n");
            ObjSep msep { w };
            if (has_visible_qualifiers(m.qualifiers, m.qualifier_count)) {
                msep.next();
                w.key("qualifiers", depth + 3);
                w.raw("{\n");
                ObjSep qsep { w };
                emit_flat_qualifiers(w, qsep, m.qualifiers, m.qualifier_count, depth + 4,
                                     false, false, false);
                w.raw('\n');
                w.pad(depth + 3);
                w.raw('}');
            }
            if (m.has_return_value) {
                msep.next();
                w.key("return", depth + 3);
                w.raw("{\n");
                emit_property_body(w, m.return_value, depth + 4,
                                   nullptr, nullptr, false, -1, false);
                w.pad(depth + 3);
                w.raw('}');
            }
            if (m.param_count > 0) {
                msep.next();
                w.key("parameters", depth + 3);
                w.raw("[\n");
                for (uint32_t k = 0; k < m.param_count; ++k) {
                    const BmfMethodParam &mp = m.params[k];
                    w.pad(depth + 4);
                    w.raw("{\n");
                    emit_property_body(w, mp.prop, depth + 5,
                                       mp.prop.name.ptr ? mp.prop.name.ptr : "",
                                       compact_direction(mp.direction),
                                       !m.params_merged_by_id, mp.id,
                                       m.params_merged_by_id);
                    w.pad(depth + 4);
                    w.raw((k + 1 < m.param_count) ? "},\n" : "}\n");
                }
                w.pad(depth + 3);
                w.raw(']');
            }
            w.raw('\n');
            w.pad(depth + 2);
            w.raw((i + 1 < c.method_count) ? "},\n" : "}\n");
        }
        w.pad(depth + 1);
        w.raw('}');
    }
    w.raw('\n');
    w.pad(depth);
    w.raw('}');
}

}  // namespace

std::string bmf_emit_json(const BmfDocument &doc, int indent_step) {
    JsonWriter w(indent_step);
    w.raw("{\n");
    ObjSep sep { w };

    uint32_t inst_count = 0;
    for (uint32_t i = 0; i < doc.object_count; ++i) {
        if (doc.objects[i].is_instance)
            ++inst_count;
    }

    if (inst_count > 0) {
        sep.next();
        w.key("Instances", 1);
        w.raw("[\n");
        uint32_t emitted = 0;
        for (uint32_t i = 0; i < doc.object_count; ++i) {
            if (!doc.objects[i].is_instance)
                continue;
            emit_instance(w, doc.objects[i], 2);
            ++emitted;
            w.raw((emitted < inst_count) ? ",\n" : "\n");
        }
        w.pad(1);
        w.raw(']');
    }

    std::map<std::string, uint32_t> seen_keys;
    for (uint32_t i = 0; i < doc.object_count; ++i) {
        const BmfClass &c = doc.objects[i];
        if (c.is_instance)
            continue;
        std::string key = !c.name.empty()
                              ? std::string(c.name.ptr, c.name.len)
                              : ("class " + std::to_string(i));
        uint32_t &cnt = seen_keys[key];
        ++cnt;
        if (cnt > 1)
            key += "_" + std::to_string(cnt);

        sep.next();
        w.key(key, 1);
        w.raw('\n');
        emit_class(w, c, 1);
    }

    if (doc.unmatched_flavors > 0) {
        sep.next();
        w.key("unmatched_flavors", 1);
        w.u32(doc.unmatched_flavors);
    }

    w.raw('\n');
    w.raw("}\n");
    return w.str();
}
