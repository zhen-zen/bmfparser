//  SPDX-License-Identifier: GPL-2.0-only
//
//  cli_main.cpp
//  bmfparser
//
//  Standalone CLI for decompressing and inspecting BMF (Binary MOF) files.

#include "bmfparser/bmf_codec.hpp"
#include "bmfparser/bmf_core.hpp"
#include "bmfparser/bmf_emit.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {

enum class OutputMode {
    Json,
    Mof,
    MofCompat,
    Ast,
    Decompress,
};

static void usage(FILE *f) {
    fprintf(f,
        "Usage:\n"
        "  bmfparser [--json | --mof | --mof-compat | --ast | -d] <file.bmf|->\n"
        "\n"
        "Modes:\n"
        "  --json              Compact IORegistry-aligned JSON (default)\n"
        "  --mof               Standard MOF text (includes instances & ValueMap/Values)\n"
        "  --mof-compat        Standard MOF text matching pali/bmfdec bmf2mof\n"
        "  --ast               Lossless 1:1 BmfDocument AST JSON\n"
        "  -d, --decompress    Decompress only, write raw binary to stdout\n"
        "  -h, --help          Show this help\n");
}

static bool read_all(const char *path, std::vector<uint8_t> *out) {
    FILE *f = nullptr;
    const bool is_stdin = (strcmp(path, "-") == 0);
    if (is_stdin) {
#ifdef _WIN32
        _setmode(_fileno(stdin), _O_BINARY);
#endif
        f = stdin;
    } else {
        f = fopen(path, "rb");
        if (!f) {
            fprintf(stderr, "bmfparser: cannot open '%s': %s\n", path, strerror(errno));
            return false;
        }
    }

    static constexpr size_t kMaxInput = 32u * 1024u * 1024u;
    uint8_t chunk[16384];
    size_t n = 0;
    while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        if (out->size() > kMaxInput || n > kMaxInput - out->size()) {
            fprintf(stderr, "bmfparser: input '%s' exceeds size limit\n", path);
            if (!is_stdin) fclose(f);
            return false;
        }
        out->insert(out->end(), chunk, chunk + n);
    }

    const bool err = ferror(f) != 0;
    if (!is_stdin)
        fclose(f);
    if (err) {
        fprintf(stderr, "bmfparser: read error for '%s': %s\n", path, strerror(errno));
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char *argv[]) {
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    OutputMode mode = OutputMode::Json;
    const char *path = nullptr;

    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            usage(stdout);
            return 0;
        } else if (strcmp(arg, "--json") == 0) {
            mode = OutputMode::Json;
        } else if (strcmp(arg, "--mof") == 0) {
            mode = OutputMode::Mof;
        } else if (strcmp(arg, "--mof-compat") == 0) {
            mode = OutputMode::MofCompat;
        } else if (strcmp(arg, "--ast") == 0) {
            mode = OutputMode::Ast;
        } else if (strcmp(arg, "-d") == 0 || strcmp(arg, "--decompress") == 0) {
            mode = OutputMode::Decompress;
        } else if (arg[0] == '-' && arg[1] != '\0') {
            fprintf(stderr, "bmfparser: unknown option '%s'\n", arg);
            usage(stderr);
            return 1;
        } else if (!path) {
            path = arg;
        } else {
            fprintf(stderr, "bmfparser: unexpected argument '%s'\n", arg);
            usage(stderr);
            return 1;
        }
    }

    if (!path) {
        usage(stderr);
        return 1;
    }

    std::vector<uint8_t> raw;
    if (!read_all(path, &raw))
        return 1;

    BmfHeaderInfo info {};
    BmfStatus st = bmf_probe(raw.data(), raw.size(), &info);
    if (st != BmfStatus::Ok) {
        fprintf(stderr, "bmfparser: '%s': %s\n", path, bmf_status_str(st));
        return 1;
    }

    std::vector<uint8_t> dec(info.decompressed_size);
    size_t dec_len = 0;
    st = bmf_decompress_into(raw.data(), raw.size(), dec.data(), dec.size(), &dec_len);
    if (st != BmfStatus::Ok) {
        fprintf(stderr, "bmfparser: '%s': %s\n", path, bmf_status_str(st));
        return 1;
    }

    if (mode == OutputMode::Decompress) {
        if (fwrite(dec.data(), 1, dec_len, stdout) != dec_len || fflush(stdout) != 0) {
            fprintf(stderr, "bmfparser: write error\n");
            return 1;
        }
        return 0;
    }

    BmfArena arena {};
    bmf_arena_init(&arena, bmf_stdlib_allocator());
    BmfDocument doc {};
    BmfParseResult res = bmf_parse(dec.data(), dec_len, &arena, &doc);
    if (res.status != BmfStatus::Ok) {
        fprintf(stderr, "bmfparser: '%s': parse error at offset %u: %s (%s)\n",
                path, res.error_offset, bmf_status_str(res.status),
                res.error_msg ? res.error_msg : "");
        bmf_arena_destroy(&arena);
        return 1;
    }

    std::string out;
    switch (mode) {
        case OutputMode::Json:
            out = bmf_emit_json(doc);
            break;
        case OutputMode::Mof:
            out = bmf_emit_mof(doc, BmfMofOptions { false });
            break;
        case OutputMode::MofCompat:
            out = bmf_emit_mof(doc, BmfMofOptions { true });
            break;
        case OutputMode::Ast:
            out = bmf_emit_ast_json(doc);
            break;
        case OutputMode::Decompress:
            break;
    }

    bmf_arena_destroy(&arena);

    if (fwrite(out.data(), 1, out.size(), stdout) != out.size() || fflush(stdout) != 0) {
        fprintf(stderr, "bmfparser: write error\n");
        return 1;
    }
    return 0;
}
