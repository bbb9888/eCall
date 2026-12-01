"""
tests/test_proto_parser.py
Tests for proto3 parser and message validation.
"""
import sys, warnings
from pathlib import Path
import pytest

sys.path.insert(0, str(Path(__file__).parent.parent))

from someip_gen.proto_parser import (
    ProtoParser, parse_proto, validate_model,
    parse_and_enrich, ProtoValidationError,
    ProtoFile, ProtoMessage, ProtoField,
)
from someip_gen.fidl_parser import parse_fidl


EXAMPLE_FIDL  = Path(__file__).parent.parent / "tests" / "test-files" / "Calculator.fidl"
EXAMPLE_PROTO = Path(__file__).parent.parent / "tests" / "test-files" / "calculator.proto"


def _proto() -> ProtoFile:
    return parse_proto(EXAMPLE_PROTO)

def _model():
    """Parse and enrich so proto_package is populated."""
    from someip_gen.proto_parser import parse_and_enrich as _enrich
    import warnings
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        return _enrich(parse_fidl(EXAMPLE_FIDL), EXAMPLE_PROTO)


# ===========================================================================
# Proto parser
# ===========================================================================

class TestProtoParser:

    def test_syntax(self):
        assert _proto().syntax == "proto3"

    def test_package(self):
        assert _proto().package == "org.example.calculator"

    def test_message_count(self):
        # Add(req+rsp) Subtract(req+rsp) Divide(req+rsp)
        # Log(req+rsp) AccumulatorEvent ErrorEvent  → 10
        assert len(_proto().messages) == 13

    def test_expected_messages_present(self):
        msgs = _proto().messages
        for name in ("AddRequest", "AddResponse",
                     "SubtractRequest", "SubtractResponse",
                     "DivideRequest", "DivideResponse",
                     "MultiplyRequest", "MultiplyResponse",
                     "LogRequest",
                     "AccumulatorEvent", "ErrorEvent"):
            assert name in msgs, f"{name} missing from proto"

    def test_add_request_fields(self):
        msg = _proto().messages["AddRequest"]
        names = {f.name for f in msg.fields}
        assert names == {"a", "b"}

    def test_add_request_types(self):
        for f in _proto().messages["AddRequest"].fields:
            assert f.proto_type == "double"
            assert f.cpp_type   == "double"

    def test_divide_response_fields(self):
        by = {f.name: f for f in _proto().messages["DivideResponse"].fields}
        assert by["result"].proto_type    == "double"
        assert by["error"].proto_type     == "bool"
        assert by["error_msg"].proto_type == "string"
        assert by["error_msg"].cpp_type   == "std::string"

    def test_accumulator_event_fields(self):
        by = {f.name: f for f in _proto().messages["AccumulatorEvent"].fields}
        assert by["value"].proto_type     == "double"
        assert by["timestamp"].proto_type == "uint64"
        assert by["timestamp"].cpp_type   == "uint64_t"

    def test_field_numbers(self):
        by = {f.name: f for f in _proto().messages["AddRequest"].fields}
        assert by["a"].number == 1
        assert by["b"].number == 2

    def test_repeated_field(self):
        src = 'syntax="proto3"; message B { repeated double vals = 1; string s = 2; }'
        pf = ProtoParser(src).parse()
        by = {f.name: f for f in pf.messages["B"].fields}
        assert by["vals"].repeated is True
        assert by["vals"].cpp_type == "std::vector<double>"
        assert by["s"].repeated    is False

    def test_nested_message(self):
        src = 'syntax="proto3"; message O { message I { int32 x=1; } string n=1; }'
        pf = ProtoParser(src).parse()
        assert "I" in pf.messages["O"].nested

    def test_enum_skipped(self):
        src = 'syntax="proto3"; enum Color{RED=0;} message P{int32 x=1;}'
        pf = ProtoParser(src).parse()
        assert "P"     in pf.messages
        assert "Color" not in pf.messages

    def test_option_skipped(self):
        src = 'syntax="proto3"; option java_package="com.e"; message F{int32 x=1;}'
        pf = ProtoParser(src).parse()
        assert "F" in pf.messages
        assert len(pf.messages["F"].fields) == 1

    def test_bool_cpp_type(self):
        src = 'syntax="proto3"; message F{bool flag=1;}'
        assert ProtoParser(src).parse().messages["F"].fields[0].cpp_type == "bool"

    def test_bytes_cpp_type(self):
        src = 'syntax="proto3"; message F{bytes data=1;}'
        assert ProtoParser(src).parse().messages["F"].fields[0].cpp_type == "std::string"


# ===========================================================================
# Validation
# ===========================================================================

class TestValidation:

    def test_valid_model_passes(self):
        """validate_model must not raise when all referenced messages exist."""
        validate_model(_model(), _proto())   # no exception

    def test_missing_message_raises(self):
        from someip_gen.ir import ServiceModel, MethodDef, MethodKind
        bad_model = ServiceModel(
            service_name="Test", service_id=1, instance_id=1,
            major_version=1, minor_version=0,
            proto_package="test", proto_file="test.proto",
            proto_header="test.pb.h",
            methods=[MethodDef(
                name="m", method_id=1,
                request_message="NoSuchRequest",
                response_message="NoSuchResponse",
                kind=MethodKind.ASYNC,
            )],
        )
        with pytest.raises(ProtoValidationError, match="NoSuchRequest"):
            validate_model(bad_model, _proto())

    def test_missing_broadcast_message_raises(self):
        from someip_gen.ir import ServiceModel, BroadcastDef
        bad_model = ServiceModel(
            service_name="T", service_id=1, instance_id=1,
            major_version=1, minor_version=0,
            proto_package="t", proto_file="t.proto",
            proto_header="t.pb.h",
            broadcasts=[BroadcastDef(
                name="onFoo", event_id=1, event_group_id=1,
                message="NoSuchEvent",
            )],
        )
        with pytest.raises(ProtoValidationError, match="NoSuchEvent"):
            validate_model(bad_model, _proto())

    def test_parse_and_enrich_succeeds(self):
        from someip_gen.fidl_parser import parse_fidl as _pf
        raw = _pf(EXAMPLE_FIDL)
        model = parse_and_enrich(raw, EXAMPLE_PROTO)
        assert model is not None
        assert model.proto_package == "org.example.calculator"

    def test_package_populated_from_proto(self):
        """parse_and_enrich must set proto_package from the proto file."""
        from someip_gen.fidl_parser import parse_fidl as _pf
        raw = _pf(EXAMPLE_FIDL)
        assert raw.proto_package == ""   # empty before enrichment
        enriched = parse_and_enrich(raw, EXAMPLE_PROTO)
        assert enriched.proto_package == "org.example.calculator"

    def test_proto_without_package_raises(self):
        """Proto file with no package declaration must fail clearly."""
        import tempfile, os
        src = 'syntax = "proto3"; message Foo { int32 x = 1; }'
        with tempfile.NamedTemporaryFile(suffix=".proto", mode="w",
                                         delete=False) as f:
            f.write(src); tmp = f.name
        try:
            from someip_gen.fidl_parser import parse_fidl as _pf
            raw = _pf(EXAMPLE_FIDL)
            with pytest.raises(ProtoValidationError, match="package"):
                parse_and_enrich(raw, Path(tmp))
        finally:
            os.unlink(tmp)

    def test_faf_empty_response_not_flagged(self):
        """fire-and-forget methods have response_message="" — must not raise."""
        model = _model()
        log = next(m for m in model.methods if m.name == "log")
        assert log.is_fire_and_forget is True
        assert log.response_message   == ""
        # validate_model should skip empty response for F&F
        validate_model(model, _proto())   # no exception