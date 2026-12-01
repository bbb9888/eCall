"""
fidl_parser.py – Parse the explicit-kind FIDL format into a ServiceModel.

Every method must declare its kind in the someip{} block:

    method add {
        someip { method_id 0x0001  asynchronous }
        in  { proto AddRequest  }   ← optional: omit for no-payload call
        out { proto AddResponse }
    }

    method getStatus {
        someip { method_id 0x0002  asynchronous }
        out { proto StatusResponse }   ← in{} absent: call takes no arguments
    }

    method divide {
        someip { method_id 0x0003  synchronous }
        in  { proto DivideRequest  }
        out { proto DivideResponse }
    }

    method log {
        someip { method_id 0x0005  fire_and_forget }
        in  { proto LogRequest }
    }

    method ping {
        someip { method_id 0x0006  fire_and_forget }
    }                               ← both in{} and out{} absent

Rules
-----
- Every method someip{} block must contain exactly one kind keyword:
  asynchronous | synchronous | fire_and_forget
- Missing kind → SyntaxError (no implicit default).
- in{} is OPTIONAL for all kinds. Absent means no request payload;
  the generated call function takes no request argument.
- out{} is required for asynchronous and synchronous.
- out{} is forbidden for fire_and_forget.
- Timeout is NOT declared in the FIDL — it is a C++ default argument
  controlled by --default-timeout at generation time.
"""
from __future__ import annotations

import re
from pathlib import Path
from typing import List, Optional, Tuple

from .ir import ServiceModel, MethodDef, BroadcastDef, MethodKind, SubService


# ---------------------------------------------------------------------------
# Tokeniser
# ---------------------------------------------------------------------------

_TOKEN_RE = re.compile(
    r'(?P<LINE_COMMENT>//[^\n]*)'
    r'|(?P<BLOCK_COMMENT>/\*.*?\*/)'
    r'|(?P<NEWLINE>\n)'
    r'|(?P<SKIP>[ \t\r]+)'
    r'|(?P<NUMBER>0x[0-9A-Fa-f]+|\d+)'
    r'|(?P<LBRACE>\{)'
    r'|(?P<RBRACE>\})'
    r'|(?P<EQ>=)'
    r'|(?P<DOT>\.)'
    r'|(?P<IDENT>[A-Za-z_][A-Za-z0-9_]*)',
    re.DOTALL,
)

_KIND_KEYWORDS = {
    "asynchronous":   MethodKind.ASYNC,
    "synchronous":    MethodKind.SYNC,
    "fire_and_forget": MethodKind.FIRE_AND_FORGET,
}


class _Tok:
    __slots__ = ("kind", "value", "line")

    def __init__(self, kind: str, value: str, line: int):
        self.kind  = kind
        self.value = value
        self.line  = line

    def __repr__(self) -> str:
        return f"Token({self.kind}, {self.value!r}, L{self.line})"


def _tokenise(src: str) -> List[_Tok]:
    tokens: List[_Tok] = []
    line = 1
    pos  = 0
    while pos < len(src):
        m = _TOKEN_RE.match(src, pos)
        if not m:
            raise SyntaxError(f"Unexpected character {src[pos]!r} at line {line}")
        pos  = m.end()
        kind = m.lastgroup
        val  = m.group()
        if kind == "NEWLINE":
            line += 1
        elif kind in ("SKIP", "LINE_COMMENT"):
            pass
        elif kind == "BLOCK_COMMENT":
            line += val.count("\n")
        else:
            tokens.append(_Tok(kind, val, line))
    tokens.append(_Tok("EOF", "", line))
    return tokens


# ---------------------------------------------------------------------------
# Parser
# ---------------------------------------------------------------------------

class FIDLParser:

    def __init__(self, src: str):
        self._tokens = _tokenise(src)
        self._pos    = 0

    # ------------------------------------------------------------------
    # Helpers
    # ------------------------------------------------------------------

    def _peek(self, offset: int = 0) -> _Tok:
        idx = self._pos + offset
        return self._tokens[min(idx, len(self._tokens) - 1)]

    def _consume(self, kind: Optional[str] = None) -> _Tok:
        tok = self._tokens[self._pos]
        if kind and tok.kind != kind:
            raise SyntaxError(
                f"Expected {kind!r} but got {tok.kind}={tok.value!r} "
                f"at line {tok.line}"
            )
        self._pos += 1
        return tok

    def _expect_ident(self, value: str) -> _Tok:
        tok = self._consume("IDENT")
        if tok.value != value:
            raise SyntaxError(
                f"Expected {value!r} but got {tok.value!r} at line {tok.line}"
            )
        return tok

    def _consume_number(self) -> int:
        return int(self._consume("NUMBER").value, 0)

    def _consume_dotted(self) -> str:
        parts = [self._consume("IDENT").value]
        while self._peek().kind == "DOT":
            self._consume("DOT")
            parts.append(self._consume("IDENT").value)
        return ".".join(parts)

    # ------------------------------------------------------------------
    # Top-level
    # ------------------------------------------------------------------

    def parse(self) -> ServiceModel:
        proto_file   = ""
        service_name = ""
        sub_services: List[SubService] = []

        while self._peek().kind != "EOF":
            tok = self._peek()
            if tok.kind != "IDENT":
                raise SyntaxError(
                    f"Unexpected {tok.kind}={tok.value!r} at line {tok.line}"
                )
            kw = tok.value

            if kw == "import":
                self._pos += 1
                proto_file = self._parse_import()

            elif kw == "interface":
                self._pos += 1
                service_name, sub_services = self._parse_interface()

            else:
                raise SyntaxError(
                    f"Unknown top-level keyword {kw!r} at line {tok.line}. "
                    f"Expected: import, interface."
                )

        if not proto_file:
            raise SyntaxError("Missing 'import <file>.proto' declaration.")
        if not service_name:
            raise SyntaxError("No 'interface' block found.")

        proto_stem   = Path(proto_file).stem
        proto_header = f"{proto_stem}.pb.h"

        return ServiceModel(
            service_name  = service_name,
            major_version = 1,
            minor_version = 0,
            proto_file    = proto_file,
            proto_header  = proto_header,
            sub_services  = sub_services,
        )

    # ------------------------------------------------------------------
    # import <file>.proto
    # ------------------------------------------------------------------

    def _parse_import(self) -> str:
        filename = self._consume_dotted()
        if not filename.endswith(".proto"):
            raise SyntaxError(
                f"import target must end with .proto, got {filename!r}"
            )
        return filename

    # ------------------------------------------------------------------
    # interface <n> { … }
    # ------------------------------------------------------------------

    def _parse_interface(self):
        """Parse an interface block.

        Supports two formats:

        **New (multi-sub-service)** — interface body contains one or more
        anonymous sub-blocks each with their own service_id / instance_id::

            interface Foo {
                {
                    service_id  = 0x1234
                    instance_id = 0x0001
                    method doThing { … }
                }
                {
                    service_id  = 0x1235
                    …
                }
            }

        **Old (flat / single-service)** — service_id, instance_id, methods
        and broadcasts are declared directly inside the interface body::

            interface Foo {
                service_id  = 0x1234
                instance_id = 0x0001
                method doThing { … }
            }

        Both formats produce a list of SubService objects.
        """
        name = self._consume("IDENT").value
        self._consume("LBRACE")

        sub_services: List[SubService] = []

        if self._peek().kind == "LBRACE":
            # New multi-sub-service format
            while self._peek().kind != "RBRACE":
                tok = self._peek()
                if tok.kind == "EOF":
                    raise SyntaxError(f"Unexpected EOF inside interface '{name}'")
                if tok.kind != "LBRACE":
                    raise SyntaxError(
                        f"Expected '{{' sub-service block inside interface '{name}', "
                        f"got {tok.kind}={tok.value!r} at line {tok.line}"
                    )
                sub_services.append(self._parse_sub_service())
        else:
            # Old flat format: all declarations are at the interface level
            sub_services.append(self._parse_flat_interface_body(name))

        self._consume("RBRACE")
        return name, sub_services

    def _parse_sub_service(self) -> SubService:
        """Parse one anonymous sub-service block ``{ service_id … method … }``."""
        self._consume("LBRACE")

        service_id  = 0
        instance_id = 1
        methods:    List[MethodDef]     = []
        broadcasts: List[BroadcastDef]  = []

        while self._peek().kind != "RBRACE":
            tok = self._peek()
            if tok.kind == "EOF":
                raise SyntaxError("Unexpected EOF inside sub-service block")
            if tok.kind != "IDENT":
                raise SyntaxError(
                    f"Expected keyword inside sub-service block, "
                    f"got {tok.kind}={tok.value!r} at line {tok.line}"
                )
            kw = tok.value

            if kw == "service_id":
                self._pos += 1
                self._consume("EQ")
                service_id = self._consume_number()

            elif kw == "instance_id":
                self._pos += 1
                self._consume("EQ")
                instance_id = self._consume_number()

            elif kw == "method":
                self._pos += 1
                methods.append(self._parse_method())

            elif kw == "broadcast":
                self._pos += 1
                broadcasts.append(self._parse_broadcast())

            else:
                # Skip unknown key = value annotations
                self._pos += 1
                if self._peek().kind == "EQ":
                    self._consume("EQ")
                    self._pos += 1  # consume the value token

        self._consume("RBRACE")
        return SubService(
            service_id  = service_id,
            instance_id = instance_id,
            methods     = methods,
            broadcasts  = broadcasts,
        )

    def _parse_flat_interface_body(self, interface_name: str) -> SubService:
        """Parse old-style flat interface body into a single SubService.

        Reads until the closing ``}`` of the interface (does NOT consume it).
        """
        service_id  = 0
        instance_id = 1
        methods:    List[MethodDef]    = []
        broadcasts: List[BroadcastDef] = []

        while self._peek().kind != "RBRACE":
            tok = self._peek()
            if tok.kind == "EOF":
                raise SyntaxError(f"Unexpected EOF inside interface '{interface_name}'")
            if tok.kind != "IDENT":
                raise SyntaxError(
                    f"Expected keyword inside interface '{interface_name}', "
                    f"got {tok.kind}={tok.value!r} at line {tok.line}"
                )
            kw = tok.value

            if kw == "service_id":
                self._pos += 1
                self._consume("EQ")
                service_id = self._consume_number()

            elif kw == "instance_id":
                self._pos += 1
                self._consume("EQ")
                instance_id = self._consume_number()

            elif kw == "method":
                self._pos += 1
                methods.append(self._parse_method())

            elif kw == "broadcast":
                self._pos += 1
                broadcasts.append(self._parse_broadcast())

            else:
                raise SyntaxError(
                    f"Unknown interface keyword {kw!r} at line {tok.line}. "
                    f"Expected: service_id, instance_id, method, broadcast."
                )

        return SubService(
            service_id  = service_id,
            instance_id = instance_id,
            methods     = methods,
            broadcasts  = broadcasts,
        )

    # ------------------------------------------------------------------
    # method <n> { … }
    # ------------------------------------------------------------------

    def _parse_method(self) -> MethodDef:
        """
        Parse a method block.

        in{} is optional — omitting it means the method has no request payload
        and the generated call function takes no arguments.

        Valid combinations per kind:

          asynchronous:   in{} optional, out{} required
          synchronous:    in{} optional, out{} required
          fire_and_forget: in{} optional, out{} FORBIDDEN

        Examples:

            // with payload
            method add {
                someip { method_id 0x0001  asynchronous }
                in  { proto AddRequest  }
                out { proto AddResponse }
            }

            // without payload
            method getStatus {
                someip { method_id 0x0002  asynchronous }
                out { proto StatusResponse }
            }

            // fire-and-forget without payload (rare but valid)
            method ping {
                someip { method_id 0x0003  fire_and_forget }
            }
        """
        name = self._consume("IDENT").value
        self._consume("LBRACE")

        method_id: int              = 0
        kind: Optional[MethodKind]  = None
        request_msg:  str           = ""
        response_msg: str           = ""

        while self._peek().kind != "RBRACE":
            tok = self._peek()
            if tok.kind == "EOF":
                raise SyntaxError(f"Unexpected EOF inside method '{name}'")
            if tok.kind != "IDENT":
                raise SyntaxError(
                    f"Expected keyword inside method '{name}', "
                    f"got {tok.kind}={tok.value!r} at line {tok.line}"
                )
            kw = tok.value

            if kw == "someip":
                self._pos += 1
                method_id, kind = self._parse_method_someip(name)

            elif kw == "in":
                self._pos += 1
                request_msg = self._parse_proto_block("in")

            elif kw == "out":
                self._pos += 1
                response_msg = self._parse_proto_block("out")

            else:
                raise SyntaxError(
                    f"Unknown method keyword {kw!r} at line {tok.line}. "
                    f"Expected: someip, in, out."
                )

        self._consume("RBRACE")

        # ── Validate ────────────────────────────────────────────────────
        if kind is None:
            raise SyntaxError(
                f"Method '{name}' is missing a kind declaration in its "
                f"someip{{}} block. "
                f"Add one of: asynchronous | synchronous | fire_and_forget"
            )

        # in{} is always optional — "" means no request payload

        if kind == MethodKind.FIRE_AND_FORGET:
            if response_msg:
                raise SyntaxError(
                    f"Method '{name}' is declared fire_and_forget "
                    f"but has an 'out' block. Remove the out block."
                )
        else:
            # ASYNC and SYNC require an out block
            if not response_msg:
                raise SyntaxError(
                    f"Method '{name}' is declared {kind.value} "
                    f"but has no 'out {{ proto <Message> }}' block."
                )

        return MethodDef(
            name             = name,
            method_id        = method_id,
            request_message  = request_msg,
            response_message = response_msg,
            kind             = kind,
        )

    def _parse_method_someip(self, method_name: str) -> Tuple[int, Optional[MethodKind]]:
        """
        someip { method_id 0xXXXX  <asynchronous|synchronous|fire_and_forget> }

        Exactly one kind keyword is required.
        Raises SyntaxError if the kind is missing or duplicated.
        """
        self._consume("LBRACE")
        method_id = 0
        kind: Optional[MethodKind] = None

        while self._peek().kind != "RBRACE":
            tok = self._peek()
            if tok.kind != "IDENT":
                raise SyntaxError(
                    f"Expected keyword in someip block of '{method_name}', "
                    f"got {tok.kind}={tok.value!r} at line {tok.line}"
                )
            kw = self._consume("IDENT").value

            if kw == "method_id":
                method_id = self._consume_number()

            elif kw in _KIND_KEYWORDS:
                if kind is not None:
                    raise SyntaxError(
                        f"Method '{method_name}' someip block declares two kinds: "
                        f"'{kind.value}' and '{kw}'. Only one is allowed."
                    )
                kind = _KIND_KEYWORDS[kw]

            else:
                raise SyntaxError(
                    f"Unknown someip key {kw!r} in method '{method_name}'. "
                    f"Expected: method_id, asynchronous, synchronous, fire_and_forget."
                )

        self._consume("RBRACE")
        return method_id, kind

    # ------------------------------------------------------------------
    # broadcast <n> { … }
    # ------------------------------------------------------------------

    def _parse_broadcast(self) -> BroadcastDef:
        name = self._consume("IDENT").value
        self._consume("LBRACE")

        event_id = event_group_id = 0
        message  = ""

        while self._peek().kind != "RBRACE":
            tok = self._peek()
            if tok.kind == "EOF":
                raise SyntaxError(f"Unexpected EOF inside broadcast '{name}'")
            if tok.kind != "IDENT":
                raise SyntaxError(
                    f"Expected keyword inside broadcast '{name}', "
                    f"got {tok.kind}={tok.value!r} at line {tok.line}"
                )
            kw = tok.value

            if kw == "someip":
                self._pos += 1
                event_id, event_group_id = self._parse_broadcast_someip()
            elif kw == "out":
                self._pos += 1
                message = self._parse_proto_block("out")
            else:
                raise SyntaxError(
                    f"Unknown broadcast keyword {kw!r} at line {tok.line}. "
                    f"Expected: someip, out."
                )

        self._consume("RBRACE")

        if not message:
            raise SyntaxError(
                f"Broadcast '{name}' has no 'out {{ proto <Message> }}' block."
            )

        return BroadcastDef(
            name           = name,
            event_id       = event_id,
            event_group_id = event_group_id,
            message        = message,
        )

    def _parse_broadcast_someip(self) -> Tuple[int, int]:
        self._consume("LBRACE")
        event_id = event_group_id = 0
        while self._peek().kind != "RBRACE":
            kw = self._consume("IDENT").value
            if kw == "event_id":
                event_id = self._consume_number()
            elif kw == "event_group_id":
                event_group_id = self._consume_number()
            else:
                raise SyntaxError(f"Unknown broadcast someip key {kw!r}")
        self._consume("RBRACE")
        return event_id, event_group_id

    # ------------------------------------------------------------------
    # Shared: in { proto <Msg> }  /  out { proto <Msg> }
    # ------------------------------------------------------------------

    def _parse_proto_block(self, direction: str) -> str:
        self._consume("LBRACE")

        if self._peek().kind == "RBRACE":
            raise SyntaxError(
                f"Empty '{direction}' block — expected 'proto <MessageName>'."
            )

        self._expect_ident("proto")
        message_name = self._consume("IDENT").value

        if self._peek().kind != "RBRACE":
            extra = self._peek()
            raise SyntaxError(
                f"Only one 'proto <MessageName>' allowed per '{direction}' block, "
                f"but found extra token {extra.value!r} at line {extra.line}."
            )

        self._consume("RBRACE")
        return message_name


# ---------------------------------------------------------------------------
# Public API
# ---------------------------------------------------------------------------

def parse_fidl(path: Path, proto_header: str = "") -> ServiceModel:
    """Parse a .fidl file and return a ServiceModel (proto_package not yet set)."""
    src = path.read_text(encoding="utf-8")
    model = FIDLParser(src).parse()
    if proto_header:
        model.proto_header = proto_header
    return model