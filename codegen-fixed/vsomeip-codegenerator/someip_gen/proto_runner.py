"""
proto_runner.py – Invoke the protoc compiler as a subprocess.

Responsibilities
----------------
1. Locate the protoc binary (PATH, explicit path, or common install dirs).
2. Validate the .proto file exists and is readable before invoking protoc.
3. Run protoc with --cpp_out to generate .pb.h and .pb.cc files.
4. Capture stdout/stderr and surface clean error messages on failure.
5. Optionally run a dry-run (validate only, no output written).
6. Report the protoc version so the caller can log / assert a minimum.

What this module does NOT do
-----------------------------
- It does NOT parse .proto text (that is proto_parser.py).
- It does NOT generate SOME/IP stubs (that is generator.py + templates).
- It does NOT know anything about the IR or ServiceModel.

Typical call chain in cli.py
-----------------------------
    proto_runner.check_protoc(protoc_bin)        # version check / fail fast
    proto_runner.run_protoc(                     # generate .pb.h / .pb.cc
        proto_path  = Path("calculator.proto"),
        output_dir  = Path("gen/"),
        protoc_bin  = "protoc",                  # or "/usr/local/bin/protoc"
        proto_paths = [Path(".")],               # extra --proto_path roots
    )
"""
from __future__ import annotations

import re
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import List, Optional, Tuple


# ---------------------------------------------------------------------------
# Data types
# ---------------------------------------------------------------------------

@dataclass
class ProtocResult:
    """Outcome of a single protoc invocation."""
    success: bool
    returncode: int
    stdout: str
    stderr: str
    generated_files: List[Path]   # populated only on success
    command: List[str]            # the exact command that was run

    def raise_on_error(self) -> None:
        """Raise RuntimeError with a clean message if protoc failed."""
        if not self.success:
            cmd_str = " ".join(self.command)
            details = self.stderr.strip() or self.stdout.strip() or "(no output)"
            raise RuntimeError(
                f"protoc exited with code {self.returncode}.\n"
                f"Command : {cmd_str}\n"
                f"Details : {details}"
            )


@dataclass
class ProtocVersion:
    major: int
    minor: int
    patch: int
    raw: str   # full version string from protoc --version

    def __str__(self) -> str:
        return self.raw

    def as_tuple(self) -> Tuple[int, int, int]:
        return (self.major, self.minor, self.patch)

    def meets_minimum(self, major: int, minor: int = 0, patch: int = 0) -> bool:
        return self.as_tuple() >= (major, minor, patch)


# ---------------------------------------------------------------------------
# Binary discovery
# ---------------------------------------------------------------------------

# Fallback search paths beyond PATH (common installation locations)
_COMMON_PROTOC_PATHS = [
    "/usr/bin/protoc",
    "/usr/local/bin/protoc",
    "/opt/homebrew/bin/protoc",        # macOS ARM Homebrew
    "/usr/local/opt/protobuf/bin/protoc",  # macOS Intel Homebrew
    "/snap/bin/protoc",                # Ubuntu snap
]


def find_protoc(hint: Optional[str] = None) -> Optional[str]:
    """
    Locate the protoc binary.

    Search order:
      1. *hint* — an explicit path or name supplied by the caller / --protoc flag.
      2. PATH   — via shutil.which.
      3. Common installation directories (see _COMMON_PROTOC_PATHS).

    Returns the resolved path string, or None if not found.
    """
    candidates: List[str] = []

    if hint:
        candidates.append(hint)

    # Always try bare "protoc" via PATH
    candidates.append("protoc")

    # Then try common locations
    candidates.extend(_COMMON_PROTOC_PATHS)

    for candidate in candidates:
        resolved = shutil.which(candidate)
        if resolved:
            return resolved
        # shutil.which returns None for absolute paths that don't exist,
        # but also check absolute paths directly
        p = Path(candidate)
        if p.is_absolute() and p.is_file() and _is_executable(p):
            return str(p)

    return None


def _is_executable(path: Path) -> bool:
    """Return True if *path* is executable by the current process."""
    import os
    return os.access(str(path), os.X_OK)


def _protoc_command(protoc_bin: str) -> List[str]:
    """Return the executable prefix, including Python for .py test/tools."""
    if Path(protoc_bin).suffix.lower() == ".py":
        return [sys.executable, protoc_bin]
    return [protoc_bin]


# ---------------------------------------------------------------------------
# Version detection
# ---------------------------------------------------------------------------

_VERSION_RE = re.compile(r"libprotoc\s+(\d+)\.(\d+)\.(\d+)", re.IGNORECASE)


def get_protoc_version(protoc_bin: str = "protoc") -> ProtocVersion:
    """
    Run ``protoc --version`` and parse the result.

    Raises
    ------
    FileNotFoundError
        If *protoc_bin* is not found.
    RuntimeError
        If the version string cannot be parsed.
    """
    result = subprocess.run(
        [*_protoc_command(protoc_bin), "--version"],
        capture_output=True,
        text=True,
    )
    raw = (result.stdout + result.stderr).strip()

    m = _VERSION_RE.search(raw)
    if not m:
        raise RuntimeError(
            f"Could not parse protoc version from output: {raw!r}"
        )

    return ProtocVersion(
        major=int(m.group(1)),
        minor=int(m.group(2)),
        patch=int(m.group(3)),
        raw=raw,
    )


def check_protoc(
    protoc_bin: str = "protoc",
    min_major: int = 3,
    min_minor: int = 12,
) -> ProtocVersion:
    """
    Verify protoc is available and meets the minimum version requirement.

    Parameters
    ----------
    protoc_bin:
        Path or name of the protoc binary.
    min_major / min_minor:
        Minimum acceptable version (default: 3.12 — proto3 optional fields).

    Returns
    -------
    ProtocVersion on success.

    Raises
    ------
    FileNotFoundError
        If protoc is not found.
    RuntimeError
        If the installed version is below the minimum.
    """
    resolved = find_protoc(protoc_bin)
    if not resolved:
        raise FileNotFoundError(
            f"protoc not found (searched PATH and common locations).\n"
            f"Install with:\n"
            f"  Ubuntu/Debian : apt install protobuf-compiler\n"
            f"  macOS         : brew install protobuf\n"
            f"  Manual        : https://github.com/protocolbuffers/protobuf/releases"
        )

    version = get_protoc_version(resolved)

    if not version.meets_minimum(min_major, min_minor):
        raise RuntimeError(
            f"protoc {version} is below the required minimum "
            f"{min_major}.{min_minor}.x.\n"
            f"Please upgrade: https://github.com/protocolbuffers/protobuf/releases"
        )

    return version


# ---------------------------------------------------------------------------
# Core runner
# ---------------------------------------------------------------------------

def run_protoc(
    proto_file: Path,
    output_dir: Path,
    protoc_bin: str = "protoc",
    extra_proto_paths: Optional[List[Path]] = None,
    dry_run: bool = False,
    verbose: bool = False,
) -> ProtocResult:
    """
    Invoke protoc to generate C++ sources from *proto_file*.

    Parameters
    ----------
    proto_file:
        Path to the .proto file to compile.
    output_dir:
        Directory where .pb.h and .pb.cc will be written.
        Created automatically if it does not exist.
    protoc_bin:
        Name or absolute path of the protoc binary (default: ``"protoc"``).
        Resolved via :func:`find_protoc` before use.
    extra_proto_paths:
        Additional ``--proto_path`` roots beyond *proto_file*'s parent.
        Useful when the .proto imports files from other packages.
    dry_run:
        If True, build and log the command but do not execute it.
        Returns a ProtocResult with success=True and no generated files.
    verbose:
        If True, print the resolved command before running.

    Returns
    -------
    ProtocResult
        Always returned (never raises).  Call ``.raise_on_error()`` if you
        want the caller to handle failures via exception.

    Notes
    -----
    The generated file names are derived from *proto_file*.stem:
        ``{output_dir}/{proto_file.stem}.pb.h``
        ``{output_dir}/{proto_file.stem}.pb.cc``
    """
    # -- Validate inputs -----------------------------------------------------
    proto_file = proto_file.resolve()
    if not proto_file.exists():
        return ProtocResult(
            success=False,
            returncode=-1,
            stdout="",
            stderr=f"Proto file not found: {proto_file}",
            generated_files=[],
            command=[],
        )
    if proto_file.suffix != ".proto":
        return ProtocResult(
            success=False,
            returncode=-1,
            stdout="",
            stderr=f"Expected a .proto file, got: {proto_file.name}",
            generated_files=[],
            command=[],
        )

    # -- Resolve binary ------------------------------------------------------
    resolved_bin = find_protoc(protoc_bin)
    if not resolved_bin:
        return ProtocResult(
            success=False,
            returncode=-1,
            stdout="",
            stderr=(
                f"protoc binary not found (tried: {protoc_bin!r}).\n"
                f"Install protobuf-compiler or pass --protoc /path/to/protoc."
            ),
            generated_files=[],
            command=[protoc_bin],
        )

    # -- Prepare output directory --------------------------------------------
    output_dir = output_dir.resolve()
    if not dry_run:
        output_dir.mkdir(parents=True, exist_ok=True)

    # -- Build command -------------------------------------------------------
    proto_paths: List[Path] = [proto_file.parent]
    if extra_proto_paths:
        proto_paths.extend(extra_proto_paths)

    # Deduplicate while preserving order
    seen = set()
    unique_paths: List[Path] = []
    for p in proto_paths:
        rp = p.resolve()
        if rp not in seen:
            seen.add(rp)
            unique_paths.append(rp)

    cmd: List[str] = _protoc_command(resolved_bin)
    for pp in unique_paths:
        cmd += [f"--proto_path={pp}"]
    cmd += [f"--cpp_out={output_dir}"]
    cmd += [str(proto_file)]

    if verbose or dry_run:
        print(f"[proto_runner] command: {' '.join(cmd)}", file=sys.stderr)

    # -- Dry run shortcut ----------------------------------------------------
    if dry_run:
        return ProtocResult(
            success=True,
            returncode=0,
            stdout="",
            stderr="",
            generated_files=[],   # nothing written
            command=cmd,
        )

    # -- Execute -------------------------------------------------------------
    proc = subprocess.run(cmd, capture_output=True, text=True)

    success = (proc.returncode == 0)
    generated: List[Path] = []

    if success:
        stem = proto_file.stem
        pb_h  = output_dir / f"{stem}.pb.h"
        pb_cc = output_dir / f"{stem}.pb.cc"

        # Verify the files actually appeared (protoc sometimes exits 0
        # without writing output if the proto_path is wrong)
        missing = [f for f in (pb_h, pb_cc) if not f.exists()]
        if missing:
            return ProtocResult(
                success=False,
                returncode=0,
                stdout=proc.stdout,
                stderr=(
                    f"protoc exited successfully but these files are missing:\n"
                    + "\n".join(f"  {f}" for f in missing)
                    + "\nCheck that --proto_path covers all imports."
                ),
                generated_files=[],
                command=cmd,
            )
        generated = [pb_h, pb_cc]

    return ProtocResult(
        success=success,
        returncode=proc.returncode,
        stdout=proc.stdout,
        stderr=proc.stderr,
        generated_files=generated,
        command=cmd,
    )


# ---------------------------------------------------------------------------
# Batch runner (multiple .proto files in one call)
# ---------------------------------------------------------------------------

def run_protoc_batch(
    proto_files: List[Path],
    output_dir: Path,
    protoc_bin: str = "protoc",
    extra_proto_paths: Optional[List[Path]] = None,
    stop_on_error: bool = True,
    verbose: bool = False,
) -> List[ProtocResult]:
    """
    Run protoc for each file in *proto_files*.

    Parameters
    ----------
    proto_files:
        List of .proto files to compile.
    stop_on_error:
        If True (default), abort after the first failure.
        If False, attempt all files and collect all results.

    Returns
    -------
    List of ProtocResult, one per input file (in order).
    """
    results: List[ProtocResult] = []
    for proto_file in proto_files:
        result = run_protoc(
            proto_file=proto_file,
            output_dir=output_dir,
            protoc_bin=protoc_bin,
            extra_proto_paths=extra_proto_paths,
            verbose=verbose,
        )
        results.append(result)
        if not result.success and stop_on_error:
            break
    return results


# ---------------------------------------------------------------------------
# CLI convenience (run as a standalone script for debugging)
# ---------------------------------------------------------------------------
# Usage:
#   python -m someip_gen.proto_runner calculator.proto gen/
#   python -m someip_gen.proto_runner --dry-run calculator.proto gen/
#   python -m someip_gen.proto_runner --version

if __name__ == "__main__":
    import argparse

    ap = argparse.ArgumentParser(
        description="Invoke protoc to generate C++ files from a .proto file."
    )
    ap.add_argument("proto", nargs="?", type=Path, help=".proto file path")
    ap.add_argument("output", nargs="?", type=Path, help="Output directory")
    ap.add_argument("--protoc", default="protoc", help="protoc binary (default: protoc)")
    ap.add_argument("--proto-path", action="append", type=Path, dest="proto_paths",
                    metavar="DIR", help="Extra --proto_path roots (repeatable)")
    ap.add_argument("--dry-run", action="store_true", help="Print command, do not run")
    ap.add_argument("--version", action="store_true", help="Print protoc version and exit")
    ap.add_argument("--verbose", "-v", action="store_true")
    args = ap.parse_args()

    if args.version:
        try:
            v = check_protoc(args.protoc)
            print(f"protoc version: {v}")
        except (FileNotFoundError, RuntimeError) as e:
            print(f"ERROR: {e}", file=sys.stderr)
            sys.exit(1)
        sys.exit(0)

    if not args.proto or not args.output:
        ap.print_help()
        sys.exit(1)

    result = run_protoc(
        proto_file=args.proto,
        output_dir=args.output,
        protoc_bin=args.protoc,
        extra_proto_paths=args.proto_paths,
        dry_run=args.dry_run,
        verbose=args.verbose,
    )

    if result.success:
        for f in result.generated_files:
            print(f"Generated: {f}")
        if args.dry_run:
            print("(dry run — no files written)")
    else:
        print(f"ERROR: {result.stderr}", file=sys.stderr)
        sys.exit(result.returncode or 1)
