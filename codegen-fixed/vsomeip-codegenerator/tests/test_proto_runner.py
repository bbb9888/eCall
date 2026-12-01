"""
tests/test_proto_runner.py

Tests for proto_runner.py.

These tests are split into two groups:

  Unit tests  — run without protoc installed.  They test discovery,
                validation, result dataclasses, dry-run, and error
                handling using mocks / fake binaries.

  Integration — marked @pytest.mark.integration.  They call the real
                protoc binary and verify actual .pb.h / .pb.cc output.
                Skipped automatically when protoc is not in PATH.

Run unit tests only (CI without protoc):
    pytest tests/test_proto_runner.py -v -m "not integration"

Run everything (developer machine with protoc installed):
    pytest tests/test_proto_runner.py -v
"""
import os
import shutil
import stat
import sys
from pathlib import Path
from unittest.mock import patch, MagicMock

import pytest

sys.path.insert(0, str(Path(__file__).parent.parent))

from someip_gen.proto_runner import (
    ProtocResult,
    ProtocVersion,
    find_protoc,
    get_protoc_version,
    check_protoc,
    run_protoc,
    run_protoc_batch,
)


# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------

EXAMPLE_PROTO = Path(__file__).parent.parent / "tests" / "test-files" / "calculator.proto"

_PROTOC_AVAILABLE = shutil.which("protoc") is not None


def _fake_protoc(tmp_path: Path, exit_code: int = 0, stdout: str = "", stderr: str = "") -> Path:
    """
    Write a Python script that mimics protoc for unit tests.
    Creates .pb.h and .pb.cc output files so success-path checks pass.
    Uses Python (not /bin/sh) so behaviour is identical across platforms.
    """
    script = tmp_path / "fake_protoc.py"
    script.write_text(
        f"""#!/usr/bin/env python3
import sys, os
from pathlib import Path

args = sys.argv[1:]
if args and args[0] == "--version":
    print("libprotoc 25.1.0")
    sys.exit(0)

out_dir = None
proto_file = None
for arg in args:
    if arg.startswith("--cpp_out="):
        out_dir = arg[len("--cpp_out="):]
    elif not arg.startswith("-"):
        proto_file = arg

if out_dir and proto_file and {exit_code} == 0:
    stem = Path(proto_file).stem
    Path(out_dir).mkdir(parents=True, exist_ok=True)
    (Path(out_dir) / (stem + ".pb.h")).touch()
    (Path(out_dir) / (stem + ".pb.cc")).touch()

if "{stdout}":
    print("{stdout}")
if "{stderr}":
    print("{stderr}", file=sys.stderr)

sys.exit({exit_code})
"""
    )
    script.chmod(script.stat().st_mode | stat.S_IEXEC | stat.S_IXGRP | stat.S_IXOTH)
    return script


# ---------------------------------------------------------------------------
# ProtocVersion tests
# ---------------------------------------------------------------------------

class TestProtocVersion:

    def test_as_tuple(self):
        v = ProtocVersion(major=3, minor=21, patch=7, raw="libprotoc 3.21.7")
        assert v.as_tuple() == (3, 21, 7)

    def test_meets_minimum_exact(self):
        v = ProtocVersion(3, 12, 0, "libprotoc 3.12.0")
        assert v.meets_minimum(3, 12, 0) is True

    def test_meets_minimum_greater(self):
        v = ProtocVersion(25, 1, 0, "libprotoc 25.1.0")
        assert v.meets_minimum(3, 12) is True

    def test_meets_minimum_fails(self):
        v = ProtocVersion(3, 11, 9, "libprotoc 3.11.9")
        assert v.meets_minimum(3, 12) is False

    def test_str(self):
        v = ProtocVersion(3, 21, 7, "libprotoc 3.21.7")
        assert str(v) == "libprotoc 3.21.7"


# ---------------------------------------------------------------------------
# ProtocResult tests
# ---------------------------------------------------------------------------

class TestProtocResult:

    def _ok(self):
        return ProtocResult(
            success=True, returncode=0,
            stdout="", stderr="",
            generated_files=[Path("a.pb.h"), Path("a.pb.cc")],
            command=["protoc", "a.proto"],
        )

    def _fail(self):
        return ProtocResult(
            success=False, returncode=1,
            stdout="", stderr="syntax error at line 3",
            generated_files=[],
            command=["protoc", "--cpp_out=.", "bad.proto"],
        )

    def test_raise_on_error_ok(self):
        self._ok().raise_on_error()   # must not raise

    def test_raise_on_error_fail(self):
        with pytest.raises(RuntimeError) as exc_info:
            self._fail().raise_on_error()
        assert "syntax error at line 3" in str(exc_info.value)
        assert "code 1" in str(exc_info.value)

    def test_raise_on_error_includes_command(self):
        with pytest.raises(RuntimeError) as exc_info:
            self._fail().raise_on_error()
        assert "bad.proto" in str(exc_info.value)


# ---------------------------------------------------------------------------
# find_protoc tests
# ---------------------------------------------------------------------------

class TestFindProtoc:

    def test_finds_via_which(self, tmp_path):
        fake = _fake_protoc(tmp_path)
        with patch("shutil.which", side_effect=lambda x: str(fake) if x == "protoc" else None):
            result = find_protoc()
        assert result == str(fake)

    def test_explicit_hint_takes_priority(self, tmp_path):
        fake = _fake_protoc(tmp_path)
        # Even if PATH has something, the hint should win
        with patch("shutil.which", side_effect=lambda x: str(fake)):
            result = find_protoc(str(fake))
        assert result is not None

    def test_returns_none_when_missing(self):
        with patch("shutil.which", return_value=None):
            # Also patch Path.is_file to always return False
            with patch.object(Path, "is_file", return_value=False):
                result = find_protoc("definitely_not_real_protoc_xyz")
        assert result is None

    def test_accepts_absolute_path(self, tmp_path):
        fake = _fake_protoc(tmp_path)
        with patch("shutil.which", return_value=str(fake)):
            result = find_protoc(str(fake))
        assert result is not None


# ---------------------------------------------------------------------------
# get_protoc_version tests
# ---------------------------------------------------------------------------

class TestGetProtocVersion:

    def test_parses_version_string(self, tmp_path):
        fake = _fake_protoc(tmp_path)
        v = get_protoc_version(str(fake))
        assert v.major == 25
        assert v.minor == 1
        assert v.patch == 0
        assert "25.1.0" in v.raw

    def test_raises_on_unparseable_output(self, tmp_path):
        # Write a script that outputs garbage
        bad = tmp_path / "bad_protoc.py"
        bad.write_text("print('hello world')\n")
        bad.chmod(bad.stat().st_mode | stat.S_IEXEC)
        with pytest.raises(RuntimeError, match="Could not parse"):
            get_protoc_version(str(bad))


# ---------------------------------------------------------------------------
# check_protoc tests
# ---------------------------------------------------------------------------

class TestCheckProtoc:

    def test_passes_when_version_ok(self, tmp_path):
        fake = _fake_protoc(tmp_path)   # reports 25.1.0
        with patch("someip_gen.proto_runner.find_protoc", return_value=str(fake)):
            v = check_protoc(str(fake), min_major=3, min_minor=12)
        assert v.major == 25

    def test_raises_when_not_found(self):
        with patch("someip_gen.proto_runner.find_protoc", return_value=None):
            with pytest.raises(FileNotFoundError, match="protoc not found"):
                check_protoc("no_such_protoc")

    def test_raises_when_version_too_old(self, tmp_path):
        # fake reports 25.1.0 — require 99.0
        fake = _fake_protoc(tmp_path)
        with patch("someip_gen.proto_runner.find_protoc", return_value=str(fake)):
            with pytest.raises(RuntimeError, match="below the required minimum"):
                check_protoc(str(fake), min_major=99)


# ---------------------------------------------------------------------------
# run_protoc unit tests (with fake binary)
# ---------------------------------------------------------------------------

class TestRunProtoc:

    def test_success_returns_generated_files(self, tmp_path):
        fake = _fake_protoc(tmp_path, exit_code=0)
        result = run_protoc(EXAMPLE_PROTO, tmp_path, protoc_bin=str(fake))
        assert result.success is True
        assert result.returncode == 0
        names = {f.name for f in result.generated_files}
        assert "calculator.pb.h" in names
        assert "calculator.pb.cc" in names

    def test_generated_files_exist_on_disk(self, tmp_path):
        fake = _fake_protoc(tmp_path, exit_code=0)
        result = run_protoc(EXAMPLE_PROTO, tmp_path, protoc_bin=str(fake))
        for f in result.generated_files:
            assert f.exists(), f"{f} was not created on disk"

    def test_failure_returned_not_raised(self, tmp_path):
        fake = _fake_protoc(tmp_path, exit_code=1, stderr="bad syntax")
        result = run_protoc(EXAMPLE_PROTO, tmp_path, protoc_bin=str(fake))
        assert result.success is False
        assert result.returncode == 1
        assert "bad syntax" in result.stderr

    def test_command_recorded(self, tmp_path):
        fake = _fake_protoc(tmp_path, exit_code=0)
        result = run_protoc(EXAMPLE_PROTO, tmp_path, protoc_bin=str(fake))
        assert str(fake) in result.command
        assert any("cpp_out" in c for c in result.command)

    def test_proto_file_not_found(self, tmp_path):
        result = run_protoc(
            Path("nonexistent.proto"), tmp_path, protoc_bin="protoc"
        )
        assert result.success is False
        assert "not found" in result.stderr

    def test_wrong_extension_rejected(self, tmp_path):
        bad = tmp_path / "something.txt"
        bad.write_text("not a proto")
        result = run_protoc(bad, tmp_path, protoc_bin="protoc")
        assert result.success is False
        assert ".proto" in result.stderr

    def test_protoc_not_found_returns_failure(self, tmp_path):
        with patch("someip_gen.proto_runner.find_protoc", return_value=None):
            result = run_protoc(EXAMPLE_PROTO, tmp_path, protoc_bin="no_such_protoc")
        assert result.success is False
        assert "not found" in result.stderr

    def test_dry_run_does_not_write_files(self, tmp_path):
        fake = _fake_protoc(tmp_path, exit_code=0)
        out = tmp_path / "out"
        result = run_protoc(
            EXAMPLE_PROTO, out, protoc_bin=str(fake), dry_run=True
        )
        assert result.success is True
        assert result.generated_files == []
        # Output dir should not have been created
        assert not (out / "calculator.pb.h").exists()

    def test_dry_run_returns_command(self, tmp_path):
        fake = _fake_protoc(tmp_path, exit_code=0)
        result = run_protoc(
            EXAMPLE_PROTO, tmp_path, protoc_bin=str(fake), dry_run=True
        )
        assert len(result.command) > 0
        assert any("cpp_out" in c for c in result.command)

    def test_output_dir_created_if_missing(self, tmp_path):
        fake = _fake_protoc(tmp_path, exit_code=0)
        new_out = tmp_path / "deep" / "nested" / "out"
        assert not new_out.exists()
        run_protoc(EXAMPLE_PROTO, new_out, protoc_bin=str(fake))
        assert new_out.exists()

    def test_extra_proto_paths_in_command(self, tmp_path):
        fake = _fake_protoc(tmp_path, exit_code=0)
        extra = tmp_path / "extra_includes"
        extra.mkdir()
        result = run_protoc(
            EXAMPLE_PROTO, tmp_path,
            protoc_bin=str(fake),
            extra_proto_paths=[extra],
        )
        proto_path_args = [c for c in result.command if "proto_path" in c]
        # Should have at least 2: proto file's own dir + extra
        assert len(proto_path_args) >= 2
        assert any(str(extra) in c for c in proto_path_args)

    def test_duplicate_proto_paths_deduped(self, tmp_path):
        fake = _fake_protoc(tmp_path, exit_code=0)
        # Pass the same dir twice
        extra = EXAMPLE_PROTO.parent
        result = run_protoc(
            EXAMPLE_PROTO, tmp_path,
            protoc_bin=str(fake),
            extra_proto_paths=[extra, extra],
        )
        proto_path_args = [c for c in result.command if "proto_path" in c]
        # Deduplicated — should appear only once
        unique_vals = set(proto_path_args)
        assert len(proto_path_args) == len(unique_vals)

    def test_raise_on_error_convenience(self, tmp_path):
        fake = _fake_protoc(tmp_path, exit_code=1, stderr="compile error")
        result = run_protoc(EXAMPLE_PROTO, tmp_path, protoc_bin=str(fake))
        with pytest.raises(RuntimeError):
            result.raise_on_error()


# ---------------------------------------------------------------------------
# run_protoc_batch tests
# ---------------------------------------------------------------------------

class TestRunProtocBatch:

    def test_batch_success(self, tmp_path):
        fake = _fake_protoc(tmp_path, exit_code=0)
        results = run_protoc_batch(
            [EXAMPLE_PROTO, EXAMPLE_PROTO],
            tmp_path,
            protoc_bin=str(fake),
        )
        assert len(results) == 2
        assert all(r.success for r in results)

    def test_batch_stops_on_error_by_default(self, tmp_path):
        bad = tmp_path / "missing.proto"   # does not exist → immediate failure
        results = run_protoc_batch(
            [bad, EXAMPLE_PROTO],
            tmp_path,
            protoc_bin="protoc",
            stop_on_error=True,
        )
        # Only 1 result — stopped after first failure
        assert len(results) == 1
        assert results[0].success is False

    def test_batch_continues_on_error_when_requested(self, tmp_path):
        fake = _fake_protoc(tmp_path, exit_code=0)
        bad = tmp_path / "missing.proto"  # does not exist

        results = run_protoc_batch(
            [bad, EXAMPLE_PROTO],
            tmp_path,
            protoc_bin=str(fake),
            stop_on_error=False,
        )
        # Both attempted
        assert len(results) == 2
        assert results[0].success is False
        assert results[1].success is True

    def test_batch_empty_list(self, tmp_path):
        results = run_protoc_batch([], tmp_path)
        assert results == []


# ---------------------------------------------------------------------------
# Integration tests (require real protoc in PATH)
# ---------------------------------------------------------------------------

@pytest.mark.integration
@pytest.mark.skipif(not _PROTOC_AVAILABLE, reason="protoc not installed")
class TestRunProtocIntegration:

    def test_real_protoc_generates_files(self, tmp_path):
        result = run_protoc(EXAMPLE_PROTO, tmp_path)
        assert result.success, f"protoc failed:\n{result.stderr}"
        names = {f.name for f in result.generated_files}
        assert "calculator.pb.h" in names
        assert "calculator.pb.cc" in names

    def test_real_generated_files_are_nonempty(self, tmp_path):
        result = run_protoc(EXAMPLE_PROTO, tmp_path)
        assert result.success
        for f in result.generated_files:
            assert f.stat().st_size > 0, f"{f} is empty"

    def test_real_pb_h_contains_message_classes(self, tmp_path):
        result = run_protoc(EXAMPLE_PROTO, tmp_path)
        assert result.success
        pb_h = tmp_path / "calculator.pb.h"
        content = pb_h.read_text()
        assert "AddRequest" in content
        assert "AddResponse" in content
        assert "AccumulatorEvent" in content

    def test_real_version_check(self):
        v = check_protoc(min_major=3, min_minor=12)
        assert v.major >= 3

    def test_real_dry_run_no_output(self, tmp_path):
        out = tmp_path / "dry"
        result = run_protoc(EXAMPLE_PROTO, out, dry_run=True)
        assert result.success
        assert not (out / "calculator.pb.h").exists()
