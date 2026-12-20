# bmfparser (2.0)

Standalone, freestanding C++14 parser and decompressor for Windows WMI Binary MOF (BMF) buffers.

## Architecture

- **Layer 1 — Codec** (`include/bmfparser/bmf_codec.hpp`, `src/bmf_codec.cpp`)
  - Allocation-free, freestanding C++14 (`-fno-exceptions -fno-rtti`).
  - Clean 64-bit LSB-first DS-01 LZ77 decompressor (`bmf_ds01_decompress()`) with byte-wise bounds checks and zero macros/C-linkage/`#ifdef KERNEL`.
  - `bmf_probe()` + `bmf_decompress_into()` with strict header/payload bounds validation.
- **Layer 2 — Core parser** (`include/bmfparser/bmf_core.hpp`, `src/bmf_core.cpp`)
  - Freestanding C++14 producing a lossless, arena-backed `BmfDocument` AST via a caller-supplied `BmfAllocator`.
  - Preserves classes and duplicate `instance of` records, binary property types/array bounds, generic array qualifiers (`ValueMap`, `Values`, etc.), `BMOFQUALFLAVOR11` qualifier flavors, and merged `ID`-ordered method parameters with ASCII case-insensitive CIM keyword matching (including lowercase `id`/`in`/`out`).
  - Zero STL, `<stdio.h>`, `<uuid/uuid.h>`, `malloc`/`free`, or IOKit dependencies — safe to embed directly inside macOS kexts (`YogaSMC`).
- **Layer 3 — Userspace emitters & CLI** (`include/bmfparser/bmf_emit.hpp`, `src/bmf_emit_*.cpp`, `src/cli_main.cpp`)
  - `--json` (default): compact IORegistry-aligned JSON projection.
  - `--mof`: standard MOF text (includes `instance of` objects and `ValueMap`/`Values`).
  - `--mof-compat`: standard MOF text matching `pali/bmfdec`'s `bmf2mof` byte-for-byte.
  - `--ast`: lossless 1:1 `BmfDocument` AST JSON (declaration order, binary types, flavors, source offsets, diagnostics).
  - `-d` / `--decompress`: raw decompressed binary output.

## Build & Test

```sh
make          # builds build/libbmfcore.a and build/bmfparser
make test     # builds and runs ASan + UBSan unit tests and build/bmfparser_san
```

## CLI Usage

```sh
./build/bmfparser file.bmf                 # compact JSON (default)
./build/bmfparser --mof file.bmf           # standard MOF text
./build/bmfparser --mof-compat file.bmf    # bmf2mof-compatible MOF text
./build/bmfparser --ast file.bmf           # lossless AST JSON
./build/bmfparser -d file.bmf > out.bin    # decompress only
cat file.bmf | ./build/bmfparser --json -  # read from stdin
```

Exit code is `0` on success and `1` on any read, decompression, or parse error.

## Kernel Integration Notes

Embed only these **4 freestanding C++14 files** into a kext target (`-std=c++14 -fno-exceptions -fno-rtti`):
- `include/bmfparser/bmf_codec.hpp`
- `src/bmf_codec.cpp`
- `include/bmfparser/bmf_core.hpp`
- `src/bmf_core.cpp`

Provide a `BmfAllocator` backed by `IOMalloc`/`IOFree`, decompress with `bmf_probe()` + `bmf_decompress_into()`, parse with `bmf_parse()`, convert `BmfDocument` to `OSDictionary`/`OSArray` in a thin kext adapter, and release all AST memory in one call to `bmf_arena_destroy()`.

## License

GPL-2.0-only. See [LICENSE](LICENSE).

## Credits

- [pali/bmfdec](https://github.com/pali/bmfdec) (`c7b72f6ece126a8f686d66402009a14cb032a769`): DS-01 format reference and reference BMF parser/`bmf2mof` implementation.
- DMSDOS `dblspace_dec.c` contributors (Frank Gockel, Pavel Pisa, et al.): original DS-01 format specification/decompressor.
