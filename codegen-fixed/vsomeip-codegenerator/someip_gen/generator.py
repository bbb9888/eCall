"""
generator.py – Render Jinja2 templates against a ServiceModel.

Template rendering only.  protoc invocation lives in proto_runner.py.
"""
from __future__ import annotations
from pathlib import Path
import re

from jinja2 import Environment, FileSystemLoader, StrictUndefined

from .fidl_parser import parse_fidl
from .ir import ServiceModel, SubService
from .proto_parser import parse_proto, validate_model

_TEMPLATES_DIR = Path(__file__).parent / "templates"
_GENERIC_DIR = Path(__file__).parent / "generic"
_GENERIC_FIDL = _GENERIC_DIR / "generic.fidl"
_GENERIC_PROTO = _GENERIC_DIR / "generic.proto"


def _make_env(template_subdir: str) -> Environment:
    loader = FileSystemLoader(str(_TEMPLATES_DIR / template_subdir))
    return Environment(
        loader=loader,
        undefined=StrictUndefined,
        trim_blocks=True,
        lstrip_blocks=True,
        keep_trailing_newline=True,
    )


def _copy_bundled_file(source: Path, destination: Path) -> Path:
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text(source.read_text(encoding="utf-8"), encoding="utf-8")
    return destination


def _rewrite_generic_fidl_import(source: str, proto_name: str) -> str:
    return re.sub(
        r"^\s*import\s+generic\.proto\s*$",
        f"import {proto_name}",
        source,
        count=1,
        flags=re.MULTILINE,
    )


def load_generic_model() -> ServiceModel:
    """Load and validate the bundled generic API fragment."""
    model = parse_fidl(_GENERIC_FIDL)
    validate_model(model, parse_proto(_GENERIC_PROTO))
    return model


def merge_generic_api(user_model: ServiceModel) -> ServiceModel:
    """Add the generic API as a separate sub-service with a derived service ID.

    Service ID format (16-bit): 0xCCCS where:
    - CCC = component group (upper 3 nibbles, bits [15:4])
    - S   = service slot   (last nibble,    bits [ 3:0])

    The generic service ID is computed by zeroing the last nibble::

        generic_id = first_user_service_id & 0xFFF0

    For example, if the user defines services 0x0105 and 0x0106 the generic
    service gets ID 0x0100.

    Rules
    -----
    - Last nibble range 0x0–0x4 is reserved (generic + future system use).
      User-defined services must have last nibble >= 0x5.
    - All user-defined sub-services in one FIDL must share the same component
      group (i.e. ``service_id & 0xFFF0`` must be identical for all).
    - The derived generic service ID must not clash with any user service ID.
    - Generic method / broadcast names must not duplicate user-defined names.
    """
    if not user_model.sub_services:
        return user_model

    component_group = user_model.sub_services[0].service_id & 0xFFF0

    # Validate component grouping and reserved last-nibble range
    for ss in user_model.sub_services:
        if (ss.service_id & 0xFFF0) != component_group:
            raise ValueError(
                f"Sub-service 0x{ss.service_id:04X} belongs to a different component group. "
                f"All services in one FIDL must share component group 0x{component_group:04X}."
            )

        if (ss.service_id & 0x000F) <= 0x04:
            raise ValueError(
                f"Sub-service 0x{ss.service_id:04X} uses reserved last-nibble range "
                f"0x0–0x4. User-defined services must have last nibble >= 0x5."
            )

    generic_service_id = component_group  # last nibble = 0x0

    user_ids = {ss.service_id for ss in user_model.sub_services}
    if generic_service_id in user_ids:
        raise ValueError(
            f"Derived generic service ID 0x{generic_service_id:04X} conflicts "
            f"with a user-defined sub-service."
        )

    generic_model = load_generic_model()

    # Collect all generic methods / broadcasts
    all_generic_methods    = [m for gs in generic_model.sub_services for m in gs.methods]
    all_generic_broadcasts = [b for gs in generic_model.sub_services for b in gs.broadcasts]

    # Name-conflict check against the entire user model
    existing_method_names    = {m.name for m in user_model.methods}
    existing_broadcast_names = {b.name for b in user_model.broadcasts}
    for m in all_generic_methods:
        if m.name in existing_method_names:
            raise ValueError(
                f"Generic API method '{m.name}' conflicts with a user-defined method."
            )
    for b in all_generic_broadcasts:
        if b.name in existing_broadcast_names:
            raise ValueError(
                f"Generic API broadcast '{b.name}' conflicts with a user-defined broadcast."
            )

    generic_ss = SubService(
        service_id  = generic_service_id,
        instance_id = user_model.instance_id,
        methods     = all_generic_methods,
        broadcasts  = all_generic_broadcasts,
    )
    user_model.sub_services.append(generic_ss)
    return user_model


def _inject_package_into_proto(source: str, package_name: str) -> str:
    """Return proto3 source text with *package_name* injected after the syntax line.

    If a package declaration already exists it is replaced.  The package name
    may be supplied as a bare dotted identifier (``someip.gen.helloworld``) or
    as a full proto declaration (``package someip.gen.helloworld;``) – both are
    accepted.
    """
    # Normalise: strip leading 'package ' keyword and trailing ';' if present
    pkg = package_name.strip()
    if pkg.lower().startswith("package "):
        pkg = pkg[len("package "):].strip()
    pkg = pkg.rstrip(";")

    package_line = f"package {pkg};"

    # Replace existing declaration
    existing = re.compile(
        r"^\s*package\s+[A-Za-z_][A-Za-z0-9_.]*\s*;",
        re.MULTILINE,
    )
    if existing.search(source):
        return existing.sub(package_line, source, count=1)

    # Insert after `syntax = "proto3";`
    syntax_re = re.compile(r'(^\s*syntax\s*=\s*"proto3"\s*;)', re.MULTILINE)
    m = syntax_re.search(source)
    if m:
        return source[: m.end()] + "\n" + package_line + source[m.end():]

    # Fallback: prepend
    return package_line + "\n" + source


def materialise_generic_sources(
    output_dir: Path,
    generic_proto_stem: str = "generic",
    package_name: str | None = None,
) -> list[Path]:
    """Copy the bundled generic source files into *output_dir*.

    When *package_name* is provided, the copied generic proto has that package
    injected so that each generated project places the generic symbols in its
    own namespace. The proto basename can also be overridden per component to
    avoid header/source filename clashes across generated services.
    """
    generated = []

    generic_dir = output_dir / "generic"
    generic_dir.mkdir(parents=True, exist_ok=True)

    generic_proto_name = f"{generic_proto_stem}.proto"
    generic_fidl_text = _rewrite_generic_fidl_import(
        _GENERIC_FIDL.read_text(encoding="utf-8"),
        generic_proto_name,
    )
    generic_fidl_dst = generic_dir / _GENERIC_FIDL.name
    generic_fidl_dst.write_text(generic_fidl_text, encoding="utf-8")
    generated.append(generic_fidl_dst)

    # Write the component-specific generic proto with the user-defined package injected.
    generic_proto_text = _GENERIC_PROTO.read_text(encoding="utf-8")
    if package_name:
        generic_proto_text = _inject_package_into_proto(generic_proto_text, package_name)
    generic_proto_dst = generic_dir / generic_proto_name
    generic_proto_dst.write_text(generic_proto_text, encoding="utf-8")
    generated.append(generic_proto_dst)

    return generated


def generate_server(model: ServiceModel, output_dir: Path) -> list[Path]:
    """Render server stub (header + implementation) into *output_dir*."""
    env = _make_env("server")
    ctx = {"model": model}
    generated = []
    client_dir = output_dir / "stub"
    client_dir.mkdir(parents=True, exist_ok=True)

    for tmpl_name, out_name in [
        ("ServiceStub.hpp.j2", f"{model.stub_class}.hpp"),
        ("ServiceStub.cpp.j2", f"{model.stub_class}.cpp"),
    ]:
        rendered = env.get_template(tmpl_name).render(**ctx)
        out_path = output_dir / "stub" / out_name
        out_path.write_text(rendered, encoding="utf-8")
        generated.append(out_path)

    return generated


def generate_client(model: ServiceModel, output_dir: Path) -> list[Path]:
    """Render client proxy (header + implementation) into *output_dir*."""
    env = _make_env("client")
    ctx = {"model": model}
    generated = []
    client_dir = output_dir / "proxy"
    client_dir.mkdir(parents=True, exist_ok=True)

    for tmpl_name, out_name in [
        ("ServiceProxy.hpp.j2", f"{model.proxy_class}.hpp"),
        ("ServiceProxy.cpp.j2", f"{model.proxy_class}.cpp"),
    ]:
        rendered = env.get_template(tmpl_name).render(**ctx)
        out_path = output_dir / "proxy" / out_name
        out_path.write_text(rendered, encoding="utf-8")
        generated.append(out_path)

    return generated

#def generate_enumeration(model: ServiceModel, output_dir: Path) -> list[Path]:
#    """Render enumeration list (header) into *output_dir*."""
#    env = _make_env("enum")
#    ctx = {"model": model}
#    generated = []
#    common_dir = output_dir.parent / "someip_common"
#    common_dir.mkdir(parents=True, exist_ok=True)
#
#    for tmpl_name, out_name in [
#        ("enumerationList.hpp.j2", "EnumerationList.hpp"),
#    ]:
#        rendered = env.get_template(tmpl_name).render(**ctx)
#        out_path = common_dir / out_name
#        out_path.write_text(rendered, encoding="utf-8")
#        generated.append(out_path)
#
#    return generated


def generate_cmake(
    model: ServiceModel,
    output_dir: Path,
    generate_server: bool,
    generate_client: bool,
) -> Path:
    """Render CMakeLists.txt into *output_dir*."""
    env = _make_env("cmake")
    ctx = {
        "model": model,
        "generate_server": generate_server,
        "generate_client": generate_client,
    }
    rendered = env.get_template("CMakeLists.txt.j2").render(**ctx)
    out_path = output_dir / "CMakeLists.txt"
    out_path.write_text(rendered, encoding="utf-8")
    return out_path

