# bmfparser (2.0)

Standalone, freestanding C++14 parser and decompressor for Windows WMI Binary MOF (BMF) buffers.

Designed to compile cleanly in both userspace CLI/test tools and kernel environments (such as macOS IOKit kexts) with zero STL, exception, RTTI, or OS-framework dependencies in the core library.

## Status (Stage 1)

- `src/bmfdec.c` — Hardened DS-01 decompressor (byte-wise LE bitstream reader, odd-length tail safe)
- `include/bmfparser/bmf_codec.hpp`, `src/bmf_codec.cpp` — Allocation-free `bmf_probe()` and `bmf_decompress_into()`
- `tests/test_codec.cpp` — ASan/UBSan codec regression suite

Planned next stages:
- Stage 2: Bounded core parser (`bmf_core`) & lossless `--ast` JSON output
- Stage 3: Standard MOF text emitter (`--mof`) verified against `pali/bmfdec`
- Stage 4: Compact IORegistry-aligned JSON emitter (`--json`), CLI, and CI
- Stage 5: `YogaSMC` integration (`bmf_iokit` adapter)

## Build & Test

```sh
make
make test
```

## License

GPL-2.0-only. See [LICENSE](LICENSE).

## Credits

- [pali/bmfdec](https://github.com/pali/bmfdec) (`c7b72f6ece126a8f686d66402009a14cb032a769`): DS-01 decompressor and reference BMF format implementation
- DMSDOS `dblspace_dec.c` contributors (Frank Gockel, Pavel Pisa, et al.)
