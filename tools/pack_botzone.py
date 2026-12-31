#!/usr/bin/env python3
"""
Topological single-file packer for Botzone EinStein C++17 submission (V2).
Merges src/core/* and src/botzone/* into dist/botzone_submit.cpp with:
  - Keep-Running enabled by default (optional --single-turn)
  - `#pragma GCC optimize("O3")` for Botzone Linux x86-64
  - Cross-platform mmap header guards preserved (zero-warning compilation on Windows & Linux)
  - Verification with `g++ -O3 -std=c++17 -D_BOTZONE_ONLINE -Wall -Wextra -Wpedantic -Werror`
"""

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

# Topological dependency order of headers and source files for Botzone build
HEADERS_ORDER = [
    "src/core/types.h",
    "src/core/dice_table.h",
    "src/core/opening.h",
    "src/core/race_table.h",
    "src/core/board.h",
    "src/core/tb_common.h",
    "src/core/tb_1v1_embed.h",
    "src/core/tb_k4_reader.h",
    "src/core/opening_book.h",
    "src/core/nn_features_v2.h",
    "src/core/nn_weights_embed.h",
    "src/core/eval_heuristic.h",
    "src/core/eval_nnue.h",
    "src/core/search.h",
    "src/botzone/protocol.h",
]

SOURCES_ORDER = [
    "src/core/dice_table.cpp",
    "src/core/opening.cpp",
    "src/core/race_table.cpp",
    "src/core/board.cpp",
    "src/core/tb_k4_reader.cpp",
    "src/core/opening_book.cpp",
    "src/core/nn_features_v2.cpp",
    "src/core/eval_heuristic.cpp",
    "src/core/eval_nnue.cpp",
    "src/core/search.cpp",
    "src/botzone/protocol.cpp",
    "src/botzone/main_botzone.cpp",
]

STD_INCLUDE_RE = re.compile(r'^\s*#include\s*<([^>]+)>\s*$')
LOCAL_INCLUDE_RE = re.compile(r'^\s*#include\s*"([^"]+)"\s*$')
PRAGMA_ONCE_RE = re.compile(r'^\s*#pragma\s+once\s*$')

# Platform-conditional system headers must remain inside their #ifdef _WIN32 / #else / #ifdef __AVX2__ blocks!
PLATFORM_HEADERS = {
    "filesystem",
    "windows.h",
    "fcntl.h",
    "sys/mman.h",
    "sys/stat.h",
    "unistd.h",
    "immintrin.h",
    "emmintrin.h",
}


def collect_and_pack(project_root: Path, output_path: Path, single_turn: bool = False) -> None:
    std_includes = []
    seen_std = set()
    sections = []

    all_files = HEADERS_ORDER + SOURCES_ORDER
    for rel in all_files:
        fpath = project_root / rel
        if not fpath.exists():
            raise FileNotFoundError(f"Missing required file for packing: {fpath}")

        body_lines = []
        with fpath.open("r", encoding="utf-8") as f:
            for line in f:
                if PRAGMA_ONCE_RE.match(line):
                    continue
                m_std = STD_INCLUDE_RE.match(line)
                if m_std:
                    hdr = m_std.group(1)
                    if hdr in PLATFORM_HEADERS:
                        body_lines.append(line.rstrip("\r\n"))
                        continue
                    if hdr not in seen_std:
                        seen_std.add(hdr)
                        std_includes.append(hdr)
                    continue
                m_loc = LOCAL_INCLUDE_RE.match(line)
                if m_loc:
                    # Local project headers are already inlined in topological order
                    continue
                body_lines.append(line.rstrip("\r\n"))

        sections.append((rel, "\n".join(body_lines).strip()))

    output_path.parent.mkdir(parents=True, exist_ok=True)
    with output_path.open("w", encoding="utf-8", newline="\n") as out:
        out.write("// ============================================================\n")
        out.write("// Auto-generated single-file Botzone submission (EinStein V2 C++17)\n")
        out.write("// Packed by tools/pack_botzone.py — DO NOT EDIT DIRECTLY\n")
        out.write("// ============================================================\n\n")
        out.write("#if defined(__GNUC__) && !defined(__clang__)\n")
        out.write("#pragma GCC optimize(\"O3\")\n")
        out.write("#endif\n\n")
        if single_turn:
            out.write("#define EWN_BOTZONE_SINGLE_TURN 1\n\n")

        for hdr in sorted(std_includes):
            out.write(f"#include <{hdr}>\n")
        out.write("\n")

        for rel, body in sections:
            out.write(f"// ---------- BEGIN {rel} ----------\n")
            out.write(body)
            out.write(f"\n// ---------- END {rel} ----------\n\n")

    size_kb = output_path.stat().st_size / 1024.0
    print(f"[pack_botzone] Generated {output_path} ({size_kb:.1f} KB, keep_running={not single_turn})")


def verify_compile(output_path: Path, compiler: str = "g++") -> None:
    tmp_exe = output_path.with_suffix(".verify.exe" if os.name == "nt" else ".verify.out")
    cmd = [
        compiler,
        "-O3",
        "-std=c++17",
        "-D_BOTZONE_ONLINE",
        "-Wall",
        "-Wextra",
        "-Wpedantic",
        "-Werror",
        str(output_path),
        "-o",
        str(tmp_exe),
    ]
    print(f"[pack_botzone] Verifying compilation: {' '.join(cmd)}")
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        print("[pack_botzone] COMPILATION FAILED!", file=sys.stderr)
        print(proc.stdout, file=sys.stderr)
        print(proc.stderr, file=sys.stderr)
        sys.exit(proc.returncode)
    print("[pack_botzone] Zero-warning compilation PASSED (-O3 -D_BOTZONE_ONLINE -Werror)!")
    if tmp_exe.exists():
        tmp_exe.unlink()


def main() -> None:
    parser = argparse.ArgumentParser(description="Pack Botzone EinStein V2 C++17 single file")
    parser.add_argument("--root", default=".", help="Project root (ewn_pro)")
    parser.add_argument("--out", default="dist/botzone_submit.cpp", help="Output single .cpp path")
    parser.add_argument("--single-turn", action="store_true", help="Disable Keep-Running (legacy single-turn mode)")
    parser.add_argument("--no-verify", action="store_true", help="Skip g++ compilation verification")
    parser.add_argument("--compiler", default="g++", help="C++17 compiler for verification")
    args = parser.parse_args()

    root = Path(args.root).resolve()
    out_path = (root / args.out) if not Path(args.out).is_absolute() else Path(args.out)

    collect_and_pack(root, out_path, single_turn=args.single_turn)
    if not args.no_verify:
        verify_compile(out_path, compiler=args.compiler)


if __name__ == "__main__":
    main()
