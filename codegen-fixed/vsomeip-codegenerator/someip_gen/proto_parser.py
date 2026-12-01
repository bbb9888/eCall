"""
proto_parser.py – Parse a .proto file and validate it against the ServiceModel.

With the new FIDL format, every in{}/out{} block holds exactly one
  proto <MessageName>
reference.  This module:
  1. Parses the .proto file to extract message names and field definitions.
  2. Validates that every message referenced in the FIDL actually exists.
  3. Optionally cross-checks field names (advisory warnings, not hard errors).

It does NOT overwrite IR fields — the FIDL proto refs are the source of truth.
"""
from __future__ import annotations

import re
import warnings
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, List, Optional


# ---------------------------------------------------------------------------
# Proto3 → C++ type mapping (used by templates to render field types)
# ---------------------------------------------------------------------------

PROTO_TO_CPP: Dict[str, str] = {
    "double":   "double",
    "float":    "float",
    "int32":    "int32_t",
    "int64":    "int64_t",
    "uint32":   "uint32_t",
    "uint64":   "uint64_t",
    "sint32":   "int32_t",
    "sint64":   "int64_t",
    "fixed32":  "uint32_t",
    "fixed64":  "uint64_t",
    "sfixed32": "int32_t",
    "sfixed64": "int64_t",
    "bool":     "bool",
    "string":   "std::string",
    "bytes":    "std::string",
}


# ---------------------------------------------------------------------------
# Data structures
# ---------------------------------------------------------------------------

@dataclass
class ProtoField:
    name: str
    proto_type: str
    number: int
    repeated: bool = False
    optional: bool = False

    @property
    def cpp_type(self) -> str:
        base = PROTO_TO_CPP.get(self.proto_type, self.proto_type)
        return f"std::vector<{base}>" if self.repeated else base


@dataclass
class ProtoMessage:
    name: str
    fields: List[ProtoField] = field(default_factory=list)
    nested: Dict[str, "ProtoMessage"] = field(default_factory=dict)


@dataclass
class ProtoFile:
    syntax: str
    package: str
    messages: Dict[str, ProtoMessage]
    imports: List[str] = field(default_factory=list)


# ---------------------------------------------------------------------------
# Tokeniser
# ---------------------------------------------------------------------------

_TOKEN_RE = re.compile(
    r'(?P<BLOCK_COMMENT>/\*.*?\*/)'
    r'|(?P<LINE_COMMENT>//[^\n]*)'
    r'|(?P<NEWLINE>\n)'
    r'|(?P<SKIP>[ \t\r]+)'
    r'|(?P<NUMBER>\d+)'
    r'|(?P<EQ>=)'
    r'|(?P<LBRACE>\{)'
    r'|(?P<RBRACE>\})'
    r'|(?P<SEMI>;)'
    r'|(?P<LBRACKET>\[)'
    r'|(?P<RBRACKET>\])'
    r'|(?P<LT><)'
    r'|(?P<GT>>)'
    r'|(?P<COMMA>,)'
    r'|(?P<DOT>\.)'
    r'|(?P<STRING>"[^"]*")'
    r'|(?P<IDENT>[A-Za-z_][A-Za-z0-9_.]*)',
    re.DOTALL,
)


@dataclass
class _Token:
    kind: str
    value: str
    line: int


def _tokenise(src: str) -> List[_Token]:
    tokens: List[_Token] = []
    line = 1
    pos  = 0
    while pos < len(src):
        m = _TOKEN_RE.match(src, pos)
        if not m:
            raise SyntaxError(f"Unexpected char {src[pos]!r} at line {line}")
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
            tokens.append(_Token(kind, val, line))
    tokens.append(_Token("EOF", "", line))
    return tokens


# ---------------------------------------------------------------------------
# Proto parser
# ---------------------------------------------------------------------------

class ProtoParser:
    def __init__(self, src: str):
        self._tokens = _tokenise(src)
        self._pos    = 0

    def _peek(self) -> _Token:
        return self._tokens[self._pos]

    def _consume(self, kind: Optional[str] = None) -> _Token:
        tok = self._tokens[self._pos]
        if kind and tok.kind != kind:
            raise SyntaxError(
                f"Expected {kind!r} got {tok.kind}={tok.value!r} L{tok.line}"
            )
        self._pos += 1
        return tok

    def _skip_to_semi(self) -> None:
        while self._peek().kind not in ("SEMI", "EOF"):
            self._pos += 1
        if self._peek().kind == "SEMI":
            self._pos += 1

    def _skip_balanced(self) -> None:
        self._consume("LBRACE")
        depth = 1
        while depth > 0 and self._peek().kind != "EOF":
            k = self._peek().kind
            self._pos += 1
            if k == "LBRACE": depth += 1
            elif k == "RBRACE": depth -= 1

    def parse(self) -> ProtoFile:
        syntax = "proto3"
        package = ""
        messages: Dict[str, ProtoMessage] = {}
        imports: List[str] = []

        while self._peek().kind != "EOF":
            if self._peek().kind != "IDENT":
                self._pos += 1
                continue
            kw = self._peek().value

            if kw == "syntax":
                self._consume("IDENT"); self._consume("EQ")
                syntax = self._consume("STRING").value.strip('"')
                self._consume("SEMI")
            elif kw == "package":
                self._consume("IDENT")
                name = self._consume("IDENT").value
                while self._peek().kind == "DOT":
                    self._consume("DOT")
                    name += "." + self._consume("IDENT").value
                self._consume("SEMI")
                package = name
            elif kw == "import":
                self._consume("IDENT")
                if self._peek().kind == "IDENT" and \
                   self._peek().value in ("weak", "public"):
                    self._consume("IDENT")
                imports.append(
                    self._consume("STRING").value.strip('"'))
                self._consume("SEMI")
            elif kw == "message":
                msg = self._parse_message()
                messages[msg.name] = msg
            elif kw in ("enum", "service"):
                self._consume("IDENT"); self._consume("IDENT")
                self._skip_balanced()
            elif kw == "option":
                self._skip_to_semi()
            else:
                self._skip_to_semi()

        return ProtoFile(syntax=syntax, package=package,
                         messages=messages, imports=imports)

    def _parse_message(self) -> ProtoMessage:
        self._consume("IDENT")  # "message"
        name = self._consume("IDENT").value
        self._consume("LBRACE")
        fields: List[ProtoField] = []
        nested: Dict[str, ProtoMessage] = {}

        while self._peek().kind != "RBRACE":
            if self._peek().kind == "EOF":
                raise SyntaxError(f"EOF inside message '{name}'")
            if self._peek().kind == "IDENT":
                kw = self._peek().value
                if kw == "message":
                    sub = self._parse_message()
                    nested[sub.name] = sub
                    continue
                elif kw in ("enum", "oneof"):
                    self._consume("IDENT"); self._consume("IDENT")
                    self._skip_balanced()
                    continue
                elif kw in ("option", "reserved", "extensions"):
                    self._skip_to_semi()
                    continue
            f = self._try_parse_field()
            if f:
                fields.append(f)
            else:
                self._skip_to_semi()

        self._consume("RBRACE")
        return ProtoMessage(name=name, fields=fields, nested=nested)

    def _try_parse_field(self) -> Optional[ProtoField]:
        start = self._pos
        repeated = optional = False

        if self._peek().kind == "IDENT":
            lbl = self._peek().value
            if lbl == "repeated":
                self._consume("IDENT"); repeated = True
            elif lbl == "optional":
                self._consume("IDENT"); optional = True
            elif lbl in ("required", "map"):
                self._pos = start; return None

        if self._peek().kind != "IDENT":
            self._pos = start; return None

        type_name = self._consume("IDENT").value
        while self._peek().kind == "DOT":
            self._consume("DOT")
            type_name += "." + self._consume("IDENT").value

        if self._peek().kind != "IDENT":
            self._pos = start; return None
        field_name = self._consume("IDENT").value

        if self._peek().kind != "EQ":
            self._pos = start; return None
        self._consume("EQ")

        if self._peek().kind != "NUMBER":
            self._pos = start; return None
        number = int(self._consume("NUMBER").value)

        if self._peek().kind == "LBRACKET":
            self._consume("LBRACKET")
            while self._peek().kind not in ("RBRACKET", "EOF"):
                self._pos += 1
            if self._peek().kind == "RBRACKET":
                self._consume("RBRACKET")

        if self._peek().kind == "SEMI":
            self._consume("SEMI")

        return ProtoField(name=field_name, proto_type=type_name,
                          number=number, repeated=repeated, optional=optional)


# ---------------------------------------------------------------------------
# Public API
# ---------------------------------------------------------------------------

class ProtoValidationError(Exception):
    """Raised when a message referenced in the FIDL is missing from the proto."""


def parse_proto(path: Path) -> ProtoFile:
    """Parse a .proto file and return a ProtoFile."""
    src = path.read_text(encoding="utf-8")
    return ProtoParser(src).parse()


def validate_model(model, proto_file: ProtoFile) -> None:
    """
    Validate that every proto message referenced in the ServiceModel
    exists in *proto_file*.  Raises ProtoValidationError on missing messages.

    This is intentionally lightweight — it only checks message existence,
    not field-level type compatibility.  That is caught at C++ compile time.
    """
    msgs = proto_file.messages

    def _check(msg_name: str, context: str) -> None:
        if msg_name and msg_name not in msgs:
            raise ProtoValidationError(
                f"{context}: proto message '{msg_name}' not found in proto file.\n"
                f"Available messages: {sorted(msgs.keys())}"
            )

    for m in model.methods:
        _check(m.request_message, f"method '{m.name}' in")
        # fire-and-forget methods have no response message — skip empty string
        if m.response_message:
            _check(m.response_message, f"method '{m.name}' out")

    for b in model.broadcasts:
        _check(b.message, f"broadcast '{b.name}'")


def parse_and_enrich(fidl_model, proto_path: Path):
    """
    Parse the proto file declared by the FIDL model.

    1. Reads the proto package and writes it into fidl_model.proto_package.
       This is the single source of truth for the C++ namespace.
    2. Validates that every proto message referenced in the FIDL exists.

    Returns the enriched model.
    """
    proto_file = parse_proto(proto_path)

    if not proto_file.package:
        raise ProtoValidationError(
            f"Proto file '{proto_path.name}' has no 'package' declaration. "
            f"Add one so the generator can derive the C++ namespace."
        )

    # Populate namespace from proto — FIDL no longer declares package
    fidl_model.proto_package = proto_file.package

    validate_model(fidl_model, proto_file)
    return fidl_model