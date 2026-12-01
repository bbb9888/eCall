"""
ir.py – Internal Representation for the SOME/IP code generator.

Method kinds (all explicit — declared in the FIDL someip{} block):
  ASYNC           – non-blocking; response via on<M>Response() callback
  SYNC            – blocking; single function with default timeout argument
  FIRE_AND_FORGET – no out block, no response

A FIDL interface can now contain multiple sub-service blocks, each with its
own service_id and instance_id.  All sub-services share the same vsomeip
application and the same generated class pair (Stub / Proxy).
"""
from __future__ import annotations
from dataclasses import dataclass, field
from enum import Enum
from typing import List, Optional


def _to_pascal_case(snake: str) -> str:
    """Convert snake_case to PascalCase."""
    return "".join(w.capitalize() for w in snake.replace("-", "_").split("_") if w)


def _to_camel_case(snake: str) -> str:
    """Convert snake_case to camelCase."""
    parts = [w for w in snake.replace("-", "_").split("_") if w]
    if not parts:
        return snake
    return parts[0].lower() + "".join(w.capitalize() for w in parts[1:])

# Default timeout injected as the C++ default argument for sync calls.
# Overridable at generation time via --default-timeout.
DEFAULT_TIMEOUT_MS = 5000
DEFAULT_MAX_PAYLOAD_SIZE = 4096


class MethodKind(str, Enum):
    ASYNC           = "asynchronous"
    SYNC            = "synchronous"
    FIRE_AND_FORGET = "fire_and_forget"


@dataclass
class MethodDef:
    name: str
    method_id: int
    request_message: str
    response_message: str    # "" for FIRE_AND_FORGET
    kind: MethodKind

    @property
    def is_fire_and_forget(self) -> bool:
        return self.kind == MethodKind.FIRE_AND_FORGET

    @property
    def is_sync(self) -> bool:
        return self.kind == MethodKind.SYNC

    @property
    def is_async(self) -> bool:
        return self.kind == MethodKind.ASYNC

    @property
    def cpp_name(self) -> str:
        return self.name[0].upper() + self.name[1:]


@dataclass
class BroadcastDef:
    name: str
    event_id: int
    event_group_id: int
    message: str

    @property
    def cpp_name(self) -> str:
        return self.name[0].upper() + self.name[1:]

    @property
    def fields(self) -> list:
        return []


@dataclass
class SubService:
    """One SOME/IP service endpoint within a multi-service interface.

    Each sub-service has its own service_id and instance_id, but shares the
    vsomeip application, C++ class, and proto file with its siblings.
    """
    service_id: int
    instance_id: int
    methods: List[MethodDef] = field(default_factory=list)
    broadcasts: List[BroadcastDef] = field(default_factory=list)

    @property
    def events(self) -> List[BroadcastDef]:
        return self.broadcasts

    @property
    def service_id_const(self) -> str:
        """C++ constant name for this sub-service's service ID."""
        return f"SERVICE_ID_0x{self.service_id:04X}"


@dataclass(init=False)
class ServiceModel:
    service_name: str
    major_version: int
    minor_version: int
    proto_file: str
    proto_header: str
    proto_package: str = ""
    generic_proto_stem: str = "generic"
    generic_enabled: bool = True
    default_timeout_ms: int = DEFAULT_TIMEOUT_MS
    max_payload_size: int = DEFAULT_MAX_PAYLOAD_SIZE
    sub_services: List[SubService] = field(default_factory=list)

    def __init__(
        self,
        service_name: str,
        major_version: int,
        minor_version: int,
        proto_file: str,
        proto_header: str,
        proto_package: str = "",
        generic_proto_stem: str = "generic",
        generic_enabled: bool = True,
        default_timeout_ms: int = DEFAULT_TIMEOUT_MS,
        max_payload_size: int = DEFAULT_MAX_PAYLOAD_SIZE,
        sub_services: Optional[List[SubService]] = None,
        service_id: Optional[int] = None,
        instance_id: int = 1,
        methods: Optional[List[MethodDef]] = None,
        broadcasts: Optional[List[BroadcastDef]] = None,
    ):
        self.service_name = service_name
        self.major_version = major_version
        self.minor_version = minor_version
        self.proto_file = proto_file
        self.proto_header = proto_header
        self.proto_package = proto_package
        self.generic_proto_stem = generic_proto_stem
        self.generic_enabled = generic_enabled
        self.default_timeout_ms = default_timeout_ms
        self.max_payload_size = max_payload_size

        if sub_services is not None:
            self.sub_services = list(sub_services)
            return

        self.sub_services = [
            SubService(
                service_id=0 if service_id is None else service_id,
                instance_id=instance_id,
                methods=[] if methods is None else list(methods),
                broadcasts=[] if broadcasts is None else list(broadcasts),
            )
        ]

    # ------------------------------------------------------------------
    # Backward-compat aggregate views (first sub-service for scalar IDs)
    # ------------------------------------------------------------------

    @property
    def service_id(self) -> int:
        """First sub-service's service_id (used for single-service compat)."""
        return self.sub_services[0].service_id if self.sub_services else 0

    @property
    def instance_id(self) -> int:
        """Shared instance_id — taken from the first sub-service."""
        return self.sub_services[0].instance_id if self.sub_services else 1

    @property
    def methods(self) -> List[MethodDef]:
        """All methods across every sub-service (aggregate, read-only view)."""
        result: List[MethodDef] = []
        for ss in self.sub_services:
            result.extend(ss.methods)
        return result

    @property
    def broadcasts(self) -> List[BroadcastDef]:
        """All broadcasts across every sub-service (aggregate, read-only view)."""
        result: List[BroadcastDef] = []
        for ss in self.sub_services:
            result.extend(ss.broadcasts)
        return result

    @property
    def events(self) -> List[BroadcastDef]:
        return self.broadcasts

    @property
    def stub_class(self) -> str:
        return f"{self.service_name}ServiceStub"

    @property
    def proxy_class(self) -> str:
        return f"{self.service_name[0].upper() + self.service_name[1:]}ServiceProxy"

    @property
    def namespace(self) -> str:
        if not self.proto_package:
            raise RuntimeError(
                f"proto_package is not set on ServiceModel '{self.service_name}'. "
                f"Call parse_and_enrich() before rendering templates."
            )
        return self.proto_package.replace(".", "::")

    @property
    def generic_proto_header(self) -> str:
        return f"{self.generic_proto_stem}.pb.h"

    @property
    def generic_proto_source(self) -> str:
        return f"{self.generic_proto_stem}.pb.cc"

    @property
    def generic_proto_include(self) -> str:
        return f"proto/{self.generic_proto_header}"

    @property
    def generic_proto_file(self) -> str:
        return f"{self.generic_proto_stem}.proto"
