//  SPDX-License-Identifier: GPL-2.0-only
//
//  json_writer.hpp
//  bmfparser
//
//  Internal JSON formatting helpers shared by bmf_emit_ast.cpp and bmf_emit_json.cpp.

#ifndef BMFPARSER_INTERNAL_JSON_WRITER_HPP
#define BMFPARSER_INTERNAL_JSON_WRITER_HPP

#include "bmfparser/bmf_core.hpp"

#include <cstdio>
#include <cstring>
#include <string>

namespace bmf_internal {

class JsonWriter {
public:
    explicit JsonWriter(int indent_step) : step_(indent_step > 0 ? indent_step : 2) {}

    std::string str() const { return out_; }

    void raw(const char *s) { out_ += s; }
    void raw(char c) { out_ += c; }

    void pad(int depth) {
        out_.append(static_cast<size_t>(depth * step_), ' ');
    }

    void quoted(const char *s, size_t len) {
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
                        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                        out_ += buf;
                    } else {
                        out_ += static_cast<char>(c);
                    }
                    break;
            }
        }
        out_ += '"';
    }

    void quoted(const BmfString &s) {
        if (!s.ptr) out_ += "null";
        else quoted(s.ptr, s.len);
    }

    void quoted(const std::string &s) { quoted(s.data(), s.size()); }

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
        quoted(k, std::strlen(k));
        out_ += ": ";
    }

    void key(const BmfString &k, int depth) {
        pad(depth);
        quoted(k);
        out_ += ": ";
    }

    void key(const std::string &k, int depth) {
        pad(depth);
        quoted(k);
        out_ += ": ";
    }

    void i32(int32_t v) { out_ += std::to_string(v); }
    void u32(uint32_t v) { out_ += std::to_string(v); }
    void boolean(bool v) { out_ += (v ? "true" : "false"); }

    void value(const BmfValue &v) {
        switch (v.kind) {
            case BmfValueKind::Empty:
                out_ += "null";
                break;
            case BmfValueKind::Boolean:
                boolean(v.b);
                break;
            case BmfValueKind::Sint32:
                i32(v.i32);
                break;
            case BmfValueKind::String:
                quoted(v.str);
                break;
            case BmfValueKind::BooleanArray:
                out_ += '[';
                for (uint32_t i = 0; i < v.count; ++i) {
                    if (i > 0) out_ += ", ";
                    boolean(v.b_arr[i]);
                }
                out_ += ']';
                break;
            case BmfValueKind::Sint32Array:
                out_ += '[';
                for (uint32_t i = 0; i < v.count; ++i) {
                    if (i > 0) out_ += ", ";
                    i32(v.i32_arr[i]);
                }
                out_ += ']';
                break;
            case BmfValueKind::StringArray:
                out_ += '[';
                for (uint32_t i = 0; i < v.count; ++i) {
                    if (i > 0) out_ += ", ";
                    quoted(v.str_arr[i]);
                }
                out_ += ']';
                break;
            case BmfValueKind::RawBytes:
                hex_bytes(v.raw);
                break;
        }
    }

private:
    std::string out_;
    int         step_;
};

// Helper to emit comma-separated JSON object members cleanly.
struct ObjSep {
    JsonWriter &w;
    bool        first = true;
    void next() {
        if (!first) w.raw(",\n");
        first = false;
    }
};

}  // namespace bmf_internal

#endif  // BMFPARSER_INTERNAL_JSON_WRITER_HPP
