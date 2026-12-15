#!/usr/bin/env python3
"""Check first-party C++ formatting and naming with LLVM tools version 19."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def run(command):
    return subprocess.run(command, cwd=ROOT, capture_output=True, text=True)


def tool(name):
    executable = shutil.which(name + "-19") or shutil.which(name)
    if not executable:
        raise RuntimeError(f"Install {name} version 19 and put it on PATH")
    version = run([executable, "--version"])
    if not re.search(r"version 19\.", version.stdout):
        raise RuntimeError(f"{name} must be version 19: {version.stdout.strip()}")
    return executable


def sources():
    files = []
    for directory in ("include/tengine", "lib", "tools/tengine"):
        for path in (ROOT / directory).rglob("*"):
            relative = path.relative_to(ROOT)
            if any(
                part in {"third_party", "build", "dist"}
                or part.startswith("output")
                for part in relative.parts
            ):
                continue
            if path.suffix in (".cpp", ".h"):
                files.append(path)
    return sorted(files)


def compilation_database(build_dir, files):
    path = build_dir / "compile_commands.json"
    if not path.is_file():
        raise RuntimeError(
            f"Missing {path}; configure CMake with "
            "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"
        )
    entries = json.loads(path.read_text(encoding="utf-8"))
    by_file = {Path(entry["file"]).resolve(): entry for entry in entries}
    for source in files:
        if source.suffix == ".cpp" and source not in by_file:
            raise RuntimeError(f"{source} missing from compilation database")
    return entries


def check_header_guards(files):
    failed = False
    for source in files:
        if source.suffix != ".h":
            continue
        relative = source.relative_to(ROOT)
        if relative.parts[0] == "include":
            relative = Path(*relative.parts[1:])
        else:
            relative = Path("tengine") / relative
        guard = re.sub(r"[^A-Za-z0-9]", "_", relative.as_posix()).upper()
        text = source.read_text(encoding="utf-8")
        if not all(
            re.search(pattern, text, re.MULTILINE)
            for pattern in (
                rf"^#ifndef {guard}$",
                rf"^#define {guard}$",
                rf"^#endif // {guard}$",
            )
        ):
            print(f"{source.relative_to(ROOT)}: expected header guard {guard}")
            failed = True
    return failed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build")
    parser.add_argument("--format-only", action="store_true")
    parser.add_argument("--fix-format", action="store_true")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    files = sources()
    formatter = tool("clang-format")
    format_args = ["-i"] if args.fix_format else ["--dry-run", "--Werror"]
    result = run([formatter, *format_args, *map(str, files)])
    failed = result.returncode != 0
    failed |= check_header_guards(files)
    print(result.stdout + result.stderr, end="")
    print(f"Formatting: {len(files)} first-party C++ files", flush=True)
    if not args.format_only:
        tidy = tool("clang-tidy")
        entries = compilation_database(args.build_dir.resolve(), files)
        with tempfile.TemporaryDirectory(prefix="tengine-style-") as directory:
            (Path(directory) / "compile_commands.json").write_text(
                json.dumps(entries), encoding="utf-8"
            )

            def check(source):
                return source, run([tidy, "-p", directory, str(source)])

            units = [source for source in files if source.suffix == ".cpp"]
            with ThreadPoolExecutor(max_workers=args.jobs) as executor:
                for source, result in executor.map(check, units):
                    print(f"Lint: {source.relative_to(ROOT)}", flush=True)
                    if result.returncode or "warning:" in result.stdout:
                        print(result.stdout + result.stderr, end="", flush=True)
                    failed |= result.returncode != 0
    return int(failed)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except RuntimeError as error:
        sys.exit(str(error))
