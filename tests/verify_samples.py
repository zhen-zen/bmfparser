#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
#
# End-to-end verification of the bmfparser CLI across real BMF samples,
# with optional AML extraction (via bmfdump) and optional differential
# comparison against upstream bmf2mof (pali/bmfdec).

import argparse
import glob
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(SCRIPT_DIR)
DEFAULT_CLI = os.path.join(REPO_ROOT, "build", "bmfparser_san")


def collect_bmf_files(samples_dir: str, bmfdump: str, temp_dir: str):
    """Yield (display_name, bmf_path, optional_expected_bin_path)."""
    entries = []

    if bmfdump:
        for aml in sorted(glob.glob(os.path.join(samples_dir, "**", "*.aml"), recursive=True)):
            base = os.path.basename(aml)
            if not (base.startswith("DSDT") or base.startswith("SSDT")):
                continue
            rel = os.path.relpath(aml, samples_dir)
            sub = os.path.join(temp_dir, rel.replace(os.sep, "_"))
            os.makedirs(sub, exist_ok=True)
            ext = subprocess.run([bmfdump, "-d", aml], cwd=sub, capture_output=True, text=True)
            if ext.returncode != 0:
                continue
            for bmf in sorted(glob.glob(os.path.join(sub, "*.bmf"))):
                bin_path = bmf[:-4] + ".bin"
                entries.append((
                    rel + "/" + os.path.basename(bmf),
                    bmf,
                    bin_path if os.path.isfile(bin_path) else None,
                ))
    else:
        for bmf in sorted(glob.glob(os.path.join(samples_dir, "**", "*.bmf"), recursive=True)):
            rel = os.path.relpath(bmf, samples_dir)
            bin_path = bmf[:-4] + ".bin"
            entries.append((
                rel,
                bmf,
                bin_path if os.path.isfile(bin_path) else None,
            ))

    return entries


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Verify bmfparser CLI against a directory of BMF samples (or ACPI AML tables)."
    )
    parser.add_argument(
        "--cli",
        default=os.environ.get("BMFPARSER_CLI", DEFAULT_CLI),
        help="Path to bmfparser binary (default: %(default)s or $BMFPARSER_CLI)",
    )
    parser.add_argument(
        "--samples",
        default=os.environ.get("BMF_SAMPLES_DIR"),
        help="Directory containing .bmf files (or .aml files when --bmfdump is set); env: $BMF_SAMPLES_DIR",
    )
    parser.add_argument(
        "--bmfdump",
        default=os.environ.get("BMFDUMP"),
        help="Optional path to bmfdump for extracting .bmf/.bin blobs from DSDT/SSDT AML files; env: $BMFDUMP",
    )
    parser.add_argument(
        "--bmf2mof",
        default=os.environ.get("BMF2MOF") or shutil.which("bmf2mof"),
        help="Optional path to upstream bmf2mof for differential --mof-compat checks; env: $BMF2MOF",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()

    if not args.samples:
        print("ERROR: --samples (or $BMF_SAMPLES_DIR) is required", file=sys.stderr)
        return 1

    for label, path in (("cli", args.cli), ("samples", args.samples)):
        if not os.path.exists(path):
            print(f"ERROR: missing {label} path: {path}", file=sys.stderr)
            return 1

    for label, path in (("bmfdump", args.bmfdump), ("bmf2mof", args.bmf2mof)):
        if path and not os.path.exists(path):
            print(f"ERROR: missing {label} path: {path}", file=sys.stderr)
            return 1

    total = 0
    passed = 0
    compat_checked = 0
    compat_exact = 0
    total_instances = 0
    total_valuemaps = 0
    errors = []

    with tempfile.TemporaryDirectory() as td:
        # Negative test: malformed input must exit non-zero.
        bad_file = os.path.join(td, "bad.bmf")
        with open(bad_file, "wb") as f:
            f.write(b"FOMB\x01\x00\x00\x00\x40\x00\x00\x00\x40\x00\x00\x00")
        r_bad = subprocess.run([args.cli, bad_file], capture_output=True)
        if r_bad.returncode == 0:
            errors.append("malformed input returned exit code 0")

        samples = collect_bmf_files(args.samples, args.bmfdump, td)
        if not samples:
            print(f"ERROR: no BMF samples found under {args.samples}", file=sys.stderr)
            return 1

        for name, bmf, expected_bin in samples:
            total += 1

            # 1. -d decompression parity (when companion .bin exists) or smoke check
            r_dec = subprocess.run([args.cli, "-d", bmf], capture_output=True)
            if r_dec.returncode != 0:
                errors.append(f"{name}: -d failed (rc={r_dec.returncode})")
                continue
            if expected_bin:
                with open(expected_bin, "rb") as f:
                    exp_bytes = f.read()
                if r_dec.stdout != exp_bytes:
                    errors.append(f"{name}: -d output differs from companion .bin")
                    continue

            # 2. --json validity
            r_json = subprocess.run([args.cli, "--json", bmf], capture_output=True, text=True)
            if r_json.returncode != 0:
                errors.append(f"{name}: --json failed: {r_json.stderr.strip()}")
                continue
            try:
                jobj = json.loads(r_json.stdout)
            except json.JSONDecodeError as e:
                errors.append(f"{name}: invalid --json: {e}")
                continue
            if jobj.get("unmatched_flavors", 0) != 0:
                errors.append(f"{name}: --json reported unmatched_flavors")
                continue

            # 3. --ast validity & diagnostics
            r_ast = subprocess.run([args.cli, "--ast", bmf], capture_output=True, text=True)
            if r_ast.returncode != 0:
                errors.append(f"{name}: --ast failed: {r_ast.stderr.strip()}")
                continue
            try:
                ast = json.loads(r_ast.stdout)
            except json.JSONDecodeError as e:
                errors.append(f"{name}: invalid --ast: {e}")
                continue
            if ast["unmatched_flavors"] != 0 or ast["unknown_flavor_bits"] != 0:
                errors.append(f"{name}: --ast reported flavor diagnostics")
                continue

            # 4. --mof (full)
            r_mof = subprocess.run([args.cli, "--mof", bmf], capture_output=True, text=True)
            if r_mof.returncode != 0:
                errors.append(f"{name}: --mof failed: {r_mof.stderr.strip()}")
                continue
            n_inst = len(re.findall(r"^instance of ", r_mof.stdout, re.MULTILINE))
            n_vm = r_mof.stdout.count("ValueMap{")
            total_instances += n_inst
            total_valuemaps += n_vm

            # 5. --mof-compat vs optional upstream bmf2mof
            if args.bmf2mof:
                compat_checked += 1
                r_compat = subprocess.run([args.cli, "--mof-compat", bmf], capture_output=True, text=True)
                r_up = subprocess.run([args.bmf2mof, bmf], capture_output=True, text=True)
                if r_compat.returncode != 0 or r_up.returncode != 0:
                    errors.append(f"{name}: --mof-compat/bmf2mof failed")
                    continue
                if r_compat.stdout == r_up.stdout:
                    compat_exact += 1
                else:
                    errors.append(f"{name}: --mof-compat differs from upstream bmf2mof")
                    continue

            # 6. stdin ("-") smoke check on --json
            with open(bmf, "rb") as f:
                r_stdin = subprocess.run([args.cli, "--json", "-"], stdin=f, capture_output=True, text=True)
            if r_stdin.returncode != 0 or r_stdin.stdout != r_json.stdout:
                errors.append(f"{name}: stdin '-' output mismatch")
                continue

            passed += 1
            print(f"OK {name} (instances={n_inst}, valuemaps={n_vm})")

    summary = f"\nSUMMARY: {passed}/{total} passed"
    if args.bmf2mof:
        summary += f", bmf2mof_exact={compat_exact}/{compat_checked}"
    summary += f", instances={total_instances}, valuemaps={total_valuemaps}"
    print(summary)

    if errors:
        print("ERRORS:", file=sys.stderr)
        for e in errors:
            print("  - " + e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
