"""Check first-party C/H changes against a Git base. Use --fix to apply formatting.

Install the matching CLI with python -m pip install clang-format==18.1.8.
The default base is HEAD for local edits; pass the merge base to check a whole PR.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[1]
VERSION = "18.1.8"
DIRECTORIES = ("App", "BSP", "Core", "HAL_Drv", "boot", "tests")


def git(*args):
    return subprocess.check_output(["git", "-c", "core.safecrlf=false", *args], cwd=ROOT)


def sources(raw):
    files = (os.fsdecode(item) for item in raw.split(b"\0") if item)
    return {name for name in files if Path(name).suffix in (".c", ".h")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", nargs="?", default="HEAD")
    parser.add_argument("--clang-format", default="clang-format")
    parser.add_argument("--fix", action="store_true")
    args = parser.parse_args()
    base = git("rev-parse", "--verify", f"{args.base}^{{tree}}").decode().strip()
    version = subprocess.check_output([args.clang_format, "--version"], text=True)
    if not re.search(r"\bversion " + re.escape(VERSION) + r"\b", version):
        raise SystemExit(f"Install clang-format=={VERSION} (found {version.strip()})")
    tracked = sources(git("diff", "--name-only", "-z", "--diff-filter=ACMRT", base, "--", *DIRECTORIES))
    new = sources(git("ls-files", "-z", "--others", "--exclude-standard", "--", *DIRECTORIES))
    checked = 0
    failed = []
    for name in sorted(tracked | new):
        lines = []
        if name not in new:
            patch = git("diff", "--no-color", "--no-ext-diff", "--unified=0", base, "--", name)
            for start, count in re.findall(rb"^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@", patch, re.M):
                length = int(count or b"1")
                if length:
                    lines.append(f"--lines={int(start)}:{int(start) + length - 1}")
            if not lines:
                continue
        flags = ["-i"] if args.fix else ["--dry-run", "--Werror", "--ferror-limit=1"]
        if subprocess.run([args.clang_format, *flags, *lines, name], cwd=ROOT).returncode:
            failed.append(name)
        checked += 1
    if failed:
        raise SystemExit(f"Formatting failed in {len(failed)} files. Re-run this command with --fix.")
    print(f"Checked changed C/H lines in {checked} files with clang-format {VERSION}")


if __name__ == "__main__":
    main()
