"""
cli.py – Command-line interface for the SOME/IP code generator.

Usage
-----
    # Proto path auto-detected from the 'import' in the FIDL:
    someip-gen --fidl Calculator.fidl --output gen/ --target both

    # Override proto search path (if proto lives in a different directory):
    someip-gen --fidl Calculator.fidl --proto-dir ../protos/ --output gen/

    # Explicit proto path (legacy / override):
    someip-gen --fidl Calculator.fidl --proto path/to/calculator.proto --output gen/
"""
import sys
from pathlib import Path

import click

from . import __version__
from .fidl_parser import parse_fidl
from .proto_parser import parse_and_enrich, ProtoValidationError
from .proto_runner import check_protoc, run_protoc_batch, find_protoc
from . import generator as gen


@click.command(name="someip-gen")
@click.version_option(version=__version__, prog_name="someip-gen")
@click.option(
    "--fidl", "fidl_path",
    required=True,
    type=click.Path(exists=True, dir_okay=False, path_type=Path),
    help="Path to the .fidl interface description file.",
)
@click.option(
    "--proto", "proto_path",
    default=None,
    type=click.Path(dir_okay=False, path_type=Path),
    help="Path to the .proto file. If omitted, resolved from the FIDL import.",
)
@click.option(
    "--proto-dir", "proto_dir",
    default=None,
    type=click.Path(file_okay=False, path_type=Path),
    help="Directory to search for the proto file declared in the FIDL import.",
)
@click.option(
    "--output", "output_dir",
    default="generated",
    show_default=True,
    type=click.Path(file_okay=False, path_type=Path),
    help="Directory where generated files are written.",
)
@click.option(
    "--target",
    type=click.Choice(["server", "client", "both"], case_sensitive=False),
    default="both",
    show_default=True,
    help="Which side(s) to generate.",
)
@click.option(
    "--cmake/--no-cmake",
    default=True,
    show_default=True,
    help="Also generate a CMakeLists.txt.",
)
@click.option(
    "--protoc",
    default="protoc",
    show_default=True,
    help="Path or name of the protoc executable.",
)
@click.option(
    "--skip-protoc",
    is_flag=True,
    default=False,
    help="Skip running protoc (useful if .pb files already exist).",
)
@click.option(
    "--default-timeout",
    default=3000,
    show_default=True,
    type=click.IntRange(min=1, max=2147483647),
    help="Default response timeout (ms) for synchronous and asynchronous calls.",
)
@click.option(
    "--generic/--no-generic",
    "generic_enabled",
    default=True,
    show_default=True,
    help="Include the generator's generic diagnostics sub-service.",
)
@click.option(
    "--max-payload-size",
    default=4096,
    show_default=True,
    type=click.IntRange(min=1, max=2147483647),
    help="Maximum accepted serialized request, response, or event size in bytes.",
)
@click.option(
    "--verbose", "-v",
    is_flag=True,
    default=False,
)
def main(
    fidl_path: Path,
    proto_path,
    proto_dir,
    output_dir: Path,
    target: str,
    cmake: bool,
    protoc: str,
    skip_protoc: bool,
    default_timeout: int,
    generic_enabled: bool,
    max_payload_size: int,
    verbose: bool,
):
    """SOME/IP client/server code generator."""

    do_server = target in ("server", "both")
    do_client = target in ("client", "both")

    output_dir.mkdir(parents=True, exist_ok=True)

    # ── Step 1: Parse FIDL ────────────────────────────────────────────────
    click.echo(f"  Parsing {fidl_path.name} …")
    model = parse_fidl(fidl_path)

    if verbose:
        click.echo(f"    service    : {model.service_name}")
        for ss in model.sub_services:
            click.echo(f"    sub-service: service_id=0x{ss.service_id:04X}  "
                       f"instance_id=0x{ss.instance_id:04X}  "
                       f"methods={[m.name for m in ss.methods]}  "
                       f"broadcasts={[b.name for b in ss.broadcasts]}")
        click.echo(f"    proto file : {model.proto_file}  →  {model.proto_header}")
        click.echo(f"    (namespace will be set from proto package)")

    # ── Step 2: Resolve the proto file path ───────────────────────────────
    # Priority: --proto flag > --proto-dir + model.proto_file > fidl dir
    if proto_path is None:
        search_dirs = []
        if proto_dir:
            search_dirs.append(Path(proto_dir))
        search_dirs.append(fidl_path.parent)   # same dir as FIDL (default)

        for d in search_dirs:
            candidate = d / model.proto_file
            if candidate.exists():
                proto_path = candidate
                break

        if proto_path is None:
            click.echo(
                f"[ERROR] Could not find '{model.proto_file}' "
                f"(declared by 'import' in the FIDL).\n"
                f"        Searched: {[str(d) for d in search_dirs]}\n"
                f"        Use --proto /path/to/{model.proto_file} to specify it.",
                err=True,
            )
            sys.exit(1)

    if verbose:
        click.echo(f"    proto path : {proto_path}")

    # ── Step 3: Validate proto messages ──────────────────────────────────
    click.echo(f"  Validating proto messages …")
    try:
        parse_and_enrich(model, proto_path)
    except ProtoValidationError as exc:
        click.echo(f"[ERROR] {exc}", err=True)
        sys.exit(1)

    model.generic_enabled = generic_enabled
    if generic_enabled:
        try:
            model = gen.merge_generic_api(model)
        except (ValueError, ProtoValidationError) as exc:
            click.echo(f"[ERROR] {exc}", err=True)
            sys.exit(1)

    model.generic_proto_stem = f"{fidl_path.stem}_generic"
    model.default_timeout_ms = default_timeout
    model.max_payload_size = max_payload_size
    proto_output_dir = output_dir / "proto"
    model.proto_header = f"proto/{Path(model.proto_header).name}"
    if verbose:
        click.echo(f"    namespace  : {model.namespace}")
        sync_methods = [m.name for m in model.methods if m.is_sync]
        if sync_methods:
            click.echo(f"    sync methods : {sync_methods}  "
                       f"(default timeout: {default_timeout} ms)")

    generated_files: list[Path] = []

    # Materialise the bundled generic source files so generated projects stay
    # self-contained.
    if model.generic_enabled:
        generated_files.extend(
            gen.materialise_generic_sources(
                output_dir,
                generic_proto_stem=model.generic_proto_stem,
                package_name=model.proto_package,
            )
        )

    # ── Step 4: Run protoc ───────────────────────────────────────────────
    if not skip_protoc:
        click.echo(f"  Checking protoc …")
        resolved_bin = find_protoc(protoc)
        if not resolved_bin:
            click.echo(
                f"[ERROR] protoc not found (tried: {protoc!r}).\n"
                f"        Install: apt install protobuf-compiler  "
                f"or  brew install protobuf\n"
                f"        Or pass --skip-protoc if .pb files already exist.",
                err=True,
            )
            sys.exit(1)
        try:
            version = check_protoc(resolved_bin)
            if verbose:
                click.echo(f"    protoc: {version}  ({resolved_bin})")
        except RuntimeError as exc:
            click.echo(f"[WARNING] {exc}", err=True)

        click.echo(f"  Running protoc on {proto_path.name} …")
        proto_inputs = [proto_path]
        if model.generic_enabled:
            proto_inputs.append(output_dir / "generic" / model.generic_proto_file)
        protoc_results = run_protoc_batch(
            proto_inputs,
            output_dir=proto_output_dir,
            protoc_bin=resolved_bin,
            verbose=verbose,
        )
        for result in protoc_results:
            if not result.success:
                click.echo(f"[ERROR] protoc failed:\n{result.stderr}", err=True)
                sys.exit(result.returncode or 1)
            generated_files.extend(result.generated_files)

    # ── Step 5: Generate SOME/IP stubs ───────────────────────────────────
    #click.echo("  Generating enumeration list …")
    #generated_files.extend(gen.generate_enumeration(model, output_dir))

    if do_server:
        click.echo("  Generating server stub …")
        generated_files.extend(gen.generate_server(model, output_dir))

    if do_client:
        click.echo("  Generating client proxy …")
        generated_files.extend(gen.generate_client(model, output_dir))

    if cmake:
        click.echo("  Generating CMakeLists.txt …")
        generated_files.append(
            gen.generate_cmake(model, output_dir, do_server, do_client)
        )

    # ── Summary ───────────────────────────────────────────────────────────
    click.echo(click.style("\nGenerated files:", bold=True))
    for f in generated_files:
        click.echo(f"  {f}")

    click.echo(click.style(
        f"\nDone — {len(generated_files)} file(s) written to {output_dir}/",
        fg="green",
    ))
