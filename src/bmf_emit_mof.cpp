//  SPDX-License-Identifier: GPL-2.0-only
//
//  bmf_emit_mof.cpp
//  bmfparser
//
//  Standard textual MOF emitter anchored to pali/bmfdec's bmf2mof.c.

#include "bmfparser/bmf_emit.hpp"

#include <cstdio>
#include <cstring>

namespace {

static void append_escaped(std::string &out, const BmfString &s) {
    if (!s.ptr)
        return;
    for (uint32_t i = 0; i < s.len; ++i) {
        const char c = s.ptr[i];
        if (c == '"' || c == '\\')
            out += '\\';
        out += c;
    }
}

static void append_type(std::string &out, const BmfProperty &p) {
    if (p.type == BmfDataType::Object) {
        if (!p.object_type.empty())
            out.append(p.object_type.ptr, p.object_type.len);
        else
            out += "unknown";
    } else if (p.type == BmfDataType::Unknown) {
        out += "unknown";
    } else {
        out += bmf_data_type_name(p.type);
    }
}

static void append_value_literal(std::string &out, const BmfValue &v) {
    switch (v.kind) {
        case BmfValueKind::Boolean:
            out += v.b ? "TRUE" : "FALSE";
            break;
        case BmfValueKind::Sint32:
            out += std::to_string(v.i32);
            break;
        case BmfValueKind::String:
            out += '"';
            append_escaped(out, v.str);
            out += '"';
            break;
        case BmfValueKind::BooleanArray:
            out += '{';
            for (uint32_t i = 0; i < v.count; ++i) {
                if (i > 0) out += ", ";
                out += v.b_arr[i] ? "TRUE" : "FALSE";
            }
            out += '}';
            break;
        case BmfValueKind::Sint32Array:
            out += '{';
            for (uint32_t i = 0; i < v.count; ++i) {
                if (i > 0) out += ", ";
                out += std::to_string(v.i32_arr[i]);
            }
            out += '}';
            break;
        case BmfValueKind::StringArray:
            out += '{';
            for (uint32_t i = 0; i < v.count; ++i) {
                if (i > 0) out += ", ";
                out += '"';
                append_escaped(out, v.str_arr[i]);
                out += '"';
            }
            out += '}';
            break;
        case BmfValueKind::RawBytes:
        case BmfValueKind::Empty:
            out += "NULL";
            break;
    }
}

static bool should_skip_qualifier(const BmfQualifier &q,
                                  bool skip_cimtype,
                                  bool skip_array_max,
                                  bool skip_param_meta,
                                  bool bmf2mof_compat) {
    if (bmf2mof_compat && q.value.is_array)
        return true;
    if (!q.name.ptr)
        return true;
    if (skip_cimtype && q.value.kind == BmfValueKind::String && bmf_ieq(q.name.ptr, "CIMTYPE"))
        return true;
    if (skip_array_max && q.value.kind == BmfValueKind::Sint32 && bmf_ieq(q.name.ptr, "MAX"))
        return true;
    if (skip_param_meta) {
        if (q.value.kind == BmfValueKind::Sint32 && bmf_ieq(q.name.ptr, "ID"))
            return true;
        if (q.value.kind == BmfValueKind::Boolean &&
            (bmf_ieq(q.name.ptr, "in") || bmf_ieq(q.name.ptr, "out")))
            return true;
    }
    return false;
}

static void append_qualifiers(std::string &out,
                              const BmfQualifier *quals,
                              uint32_t count,
                              const char *prefix,
                              bool skip_cimtype,
                              bool skip_array_max,
                              bool skip_param_meta,
                              bool bmf2mof_compat) {
    uint32_t visible = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (!should_skip_qualifier(quals[i], skip_cimtype, skip_array_max,
                                   skip_param_meta, bmf2mof_compat)) {
            ++visible;
        }
    }
    if (visible == 0 && !prefix)
        return;

    out += '[';
    if (prefix) {
        out += prefix;
        if (visible > 0)
            out += ", ";
    }

    uint32_t emitted = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const BmfQualifier &q = quals[i];
        if (should_skip_qualifier(q, skip_cimtype, skip_array_max,
                                  skip_param_meta, bmf2mof_compat)) {
            continue;
        }

        switch (q.value.kind) {
            case BmfValueKind::Boolean:
                append_escaped(out, q.name);
                if (!q.value.b)
                    out += "(FALSE)";
                break;
            case BmfValueKind::Sint32:
                append_escaped(out, q.name);
                out += '(';
                out += std::to_string(q.value.i32);
                out += ')';
                break;
            case BmfValueKind::String:
                append_escaped(out, q.name);
                out += "(\"";
                append_escaped(out, q.value.str);
                out += "\")";
                break;
            case BmfValueKind::BooleanArray:
            case BmfValueKind::Sint32Array:
            case BmfValueKind::StringArray:
                append_escaped(out, q.name);
                append_value_literal(out, q.value);
                break;
            case BmfValueKind::RawBytes:
            case BmfValueKind::Empty:
                out += "unknown";
                break;
        }

        if (q.flavor & BMF_FLAVOR_KNOWN_MASK) {
            out += " :";
            if (q.flavor & BMF_FLAVOR_TO_INSTANCE)      out += " ToInstance";
            if (q.flavor & BMF_FLAVOR_TO_SUBCLASS)      out += " ToSubclass";
            if (q.flavor & BMF_FLAVOR_DISABLE_OVERRIDE) out += " DisableOverride";
            if (q.flavor & BMF_FLAVOR_AMENDED)          out += " Amended";
        }

        ++emitted;
        if (emitted < visible)
            out += ", ";
    }
    out += ']';
}

static void append_variable(std::string &out, const BmfProperty &p,
                            const char *prefix, bool skip_param_meta,
                            bool bmf2mof_compat) {
    const size_t before = out.size();
    append_qualifiers(out, p.qualifiers, p.qualifier_count, prefix,
                      /*skip_cimtype=*/true,
                      /*skip_array_max=*/(p.is_array && p.has_array_max),
                      skip_param_meta,
                      bmf2mof_compat);
    if (out.size() > before)
        out += ' ';

    append_type(out, p);
    out += ' ';
    append_escaped(out, p.name);
    if (p.is_array) {
        out += '[';
        if (p.has_array_max)
            out += std::to_string(p.array_max);
        out += ']';
    }
}

static void append_classflags_pragma(std::string &out, int32_t flags) {
    out += "#pragma classflags(";
    switch (flags) {
        case 1:  out += "\"updateonly\""; break;
        case 2:  out += "\"createonly\""; break;
        case 32: out += "\"safeupdate\""; break;
        case 33: out += "\"updateonly\", \"safeupdate\""; break;
        case 64: out += "\"forceupdate\""; break;
        case 65: out += "\"updateonly\", \"forceupdate\""; break;
        default: out += std::to_string(flags); break;
    }
    out += ")\n";
}

static const char *direction_prefix(BmfParamDirection d) {
    switch (d) {
        case BmfParamDirection::In:      return "in";
        case BmfParamDirection::Out:     return "out";
        case BmfParamDirection::InOut:   return "in, out";
        case BmfParamDirection::Unknown: break;
    }
    return nullptr;
}

}  // namespace

std::string bmf_emit_mof(const BmfDocument &doc, BmfMofOptions opts) {
    std::string out;

    bool print_namespace = false;
    bool print_classflags = false;
    for (uint32_t i = 0; i < doc.object_count; ++i) {
        const BmfClass &c = doc.objects[i];
        if (c.is_instance && opts.bmf2mof_compat)
            continue;
        if (c.name.empty())
            continue;
        if (!c.ns.empty() && strcmp(c.ns.ptr, "root\\default") != 0)
            print_namespace = true;
        if (!c.is_instance && c.has_class_flags && c.class_flags != 0)
            print_classflags = true;
    }

    for (uint32_t i = 0; i < doc.object_count; ++i) {
        const BmfClass &c = doc.objects[i];
        if (c.name.empty())
            continue;
        if (c.is_instance && opts.bmf2mof_compat)
            continue;

        if (print_namespace) {
            out += "#pragma namespace(\"";
            if (!c.ns.empty())
                append_escaped(out, c.ns);
            else
                append_escaped(out, BmfString { "root\\default", 12u });
            out += "\")\n";
        }

        if (c.is_instance) {
            const size_t qbefore = out.size();
            append_qualifiers(out, c.qualifiers, c.qualifier_count, nullptr,
                              false, false, false, opts.bmf2mof_compat);
            if (out.size() > qbefore)
                out += '\n';

            out += "instance of ";
            append_escaped(out, c.name);
            out += " {\n";
            for (uint32_t j = 0; j < c.property_count; ++j) {
                const BmfProperty &p = c.properties[j];
                out += "  ";
                append_escaped(out, p.name);
                if (p.has_default) {
                    out += " = ";
                    append_value_literal(out, p.default_value);
                }
                out += ";\n";
            }
            out += "};\n";
            if (i + 1 < doc.object_count)
                out += '\n';
            continue;
        }

        if (print_classflags)
            append_classflags_pragma(out, c.has_class_flags ? c.class_flags : 0);

        const size_t qbefore = out.size();
        append_qualifiers(out, c.qualifiers, c.qualifier_count, nullptr,
                          false, false, false, opts.bmf2mof_compat);
        if (out.size() > qbefore)
            out += '\n';

        out += "class ";
        append_escaped(out, c.name);
        out += ' ';
        if (!c.superclass.empty()) {
            out += ": ";
            append_escaped(out, c.superclass);
            out += ' ';
        }
        out += "{\n";

        for (uint32_t j = 0; j < c.property_count; ++j) {
            out += "  ";
            append_variable(out, c.properties[j], nullptr, false, opts.bmf2mof_compat);
            out += ";\n";
        }

        if (c.property_count > 0 && c.method_count > 0)
            out += '\n';

        for (uint32_t j = 0; j < c.method_count; ++j) {
            const BmfMethod &m = c.methods[j];
            out += "  ";
            const size_t mqbefore = out.size();
            append_qualifiers(out, m.qualifiers, m.qualifier_count, nullptr,
                              false, false, false, opts.bmf2mof_compat);
            if (out.size() > mqbefore)
                out += ' ';

            if (m.has_return_value)
                append_type(out, m.return_value);
            else
                out += "void";
            out += ' ';
            append_escaped(out, m.name);
            out += '(';
            for (uint32_t k = 0; k < m.param_count; ++k) {
                const BmfMethodParam &mp = m.params[k];
                const char *prefix = m.params_merged_by_id ? direction_prefix(mp.direction) : nullptr;
                append_variable(out, mp.prop, prefix, m.params_merged_by_id, opts.bmf2mof_compat);
                if (k + 1 < m.param_count)
                    out += ", ";
            }
            out += ");\n";
        }

        out += "};\n";
        if (i + 1 < doc.object_count)
            out += '\n';
    }

    return out;
}
