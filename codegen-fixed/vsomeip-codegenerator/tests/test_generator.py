"""
tests/test_generator.py
Tests for FIDL parser, IR, and Jinja2 generator.
"""
import sys
from pathlib import Path
import pytest
from click.testing import CliRunner

sys.path.insert(0, str(Path(__file__).parent.parent))

from someip_gen.fidl_parser import parse_fidl, FIDLParser
from someip_gen.ir import (
    ServiceModel, SubService, MethodDef, BroadcastDef,
    MethodKind, DEFAULT_TIMEOUT_MS, DEFAULT_MAX_PAYLOAD_SIZE,
)
from someip_gen import generator as gen
from someip_gen.cli import main as cli_main


EXAMPLE_FIDL  = Path(__file__).parent.parent / "tests" / "test-files" / "Calculator.fidl"
EXAMPLE_PROTO = Path(__file__).parent.parent / "tests" / "test-files" / "calculator.proto"


def _model() -> ServiceModel:
    from someip_gen.proto_parser import parse_and_enrich
    return parse_and_enrich(parse_fidl(EXAMPLE_FIDL), EXAMPLE_PROTO)


def _parse(src: str) -> ServiceModel:
    return FIDLParser(src).parse()


def _base(body: str) -> str:
    return f"""
import x.proto
interface Svc {{
    service_id  = 0x0001
    instance_id = 0x0001
    {body}
}}
"""


# ===========================================================================
# Service-level attributes
# ===========================================================================

class TestServiceAttributes:
    def test_service_name(self):    assert _model().service_name     == "Calculator"
    def test_service_id(self):      assert _model().service_id       == 0x1235
    def test_instance_id(self):     assert _model().instance_id      == 0x0001
    def test_proto_file(self):      assert _model().proto_file       == "calculator.proto"
    def test_proto_header(self):    assert _model().proto_header     == "calculator.pb.h"
    def test_generic_proto_defaults(self):
        assert _model().generic_proto_stem == "generic"
        assert _model().generic_proto_file == "generic.proto"
        assert _model().generic_proto_header == "generic.pb.h"
    def test_namespace(self):       assert _model().namespace        == "org::example::calculator"
    def test_stub_class(self):      assert _model().stub_class       == "CalculatorServiceStub"
    def test_proxy_class(self):     assert _model().proxy_class      == "CalculatorServiceProxy"
    def test_default_timeout(self): assert _model().default_timeout_ms == DEFAULT_TIMEOUT_MS
    def test_generic_enabled_by_default(self): assert _model().generic_enabled is True
    def test_default_max_payload_size(self):
        assert _model().max_payload_size == DEFAULT_MAX_PAYLOAD_SIZE


# ===========================================================================
# Method kinds
# ===========================================================================

class TestMethodKinds:

    def _by(self): return {m.name: m for m in _model().methods}

    def test_method_count(self):   assert len(_model().methods) == 8

    def test_add_async(self):      assert self._by()["add"].kind      == MethodKind.ASYNC
    def test_subtract_async(self): assert self._by()["subtract"].kind == MethodKind.ASYNC
    def test_divide_sync(self):    assert self._by()["divide"].kind   == MethodKind.SYNC
    def test_multiply_sync(self):  assert self._by()["multiply"].kind == MethodKind.SYNC
    def test_log_faf(self):        assert self._by()["log"].kind      == MethodKind.FIRE_AND_FORGET

    def test_async_helpers(self):
        m = self._by()["add"]
        assert m.is_async is True and m.is_sync is False and m.is_fire_and_forget is False

    def test_sync_helpers(self):
        m = self._by()["divide"]
        assert m.is_sync is True and m.is_async is False and m.is_fire_and_forget is False

    def test_faf_helpers(self):
        m = self._by()["log"]
        assert m.is_fire_and_forget is True and m.is_async is False and m.is_sync is False

    def test_faf_empty_response(self): assert self._by()["log"].response_message == ""

    def test_method_ids(self):
        by = self._by()
        assert by["add"].method_id       == 0x0001
        assert by["subtract"].method_id  == 0x0002
        assert by["divide"].method_id    == 0x0003
        assert by["multiply"].method_id  == 0x0004
        assert by["log"].method_id       == 0x0005
        assert by["getStatus"].method_id  == 0x0006
        assert by["getVersion"].method_id == 0x0007
        assert by["ping"].method_id       == 0x0008

    def test_no_payload_async_has_empty_request(self):
        assert self._by()["getStatus"].request_message  == ""
        assert self._by()["getStatus"].is_async          is True

    def test_no_payload_sync_has_empty_request(self):
        assert self._by()["getVersion"].request_message == ""
        assert self._by()["getVersion"].is_sync          is True

    def test_no_payload_faf_has_empty_request_and_response(self):
        assert self._by()["ping"].request_message  == ""
        assert self._by()["ping"].response_message == ""
        assert self._by()["ping"].is_fire_and_forget is True


# ===========================================================================
# Broadcasts
# ===========================================================================

class TestBroadcasts:
    def test_count(self): assert len(_model().broadcasts) == 2

    def test_events_alias(self):
        m = _model(); assert m.events == m.broadcasts

    def test_names(self):
        assert {b.name for b in _model().broadcasts} == {"onAccumulatorChanged", "onError"}

    def test_messages(self):
        by = {b.name: b for b in _model().broadcasts}
        assert by["onAccumulatorChanged"].message == "AccumulatorEvent"
        assert by["onError"].message              == "ErrorEvent"


# ===========================================================================
# FIDL parser — inline snippets
# ===========================================================================

class TestFIDLInline:

    def test_async_method_parsed(self):
        m = _parse(_base("""
            method m {
                someip { method_id 0x0001  asynchronous }
                in  { proto Req }
                out { proto Rsp }
            }
        """))
        assert m.methods[0].kind == MethodKind.ASYNC

    def test_sync_method_parsed(self):
        m = _parse(_base("""
            method m {
                someip { method_id 0x0001  synchronous }
                in  { proto Req }
                out { proto Rsp }
            }
        """))
        assert m.methods[0].kind == MethodKind.SYNC

    def test_faf_method_parsed(self):
        m = _parse(_base("""
            method m {
                someip { method_id 0x0001  fire_and_forget }
                in  { proto Req }
            }
        """))
        assert m.methods[0].kind == MethodKind.FIRE_AND_FORGET
        assert m.methods[0].response_message == ""

    def test_missing_kind_raises(self):
        with pytest.raises(SyntaxError, match="kind"):
            _parse(_base("""
                method m {
                    someip { method_id 0x0001 }
                    in  { proto Req }
                    out { proto Rsp }
                }
            """))

    def test_duplicate_kind_raises(self):
        with pytest.raises(SyntaxError, match="two kinds"):
            _parse(_base("""
                method m {
                    someip { method_id 0x0001  asynchronous  synchronous }
                    in  { proto Req }
                    out { proto Rsp }
                }
            """))

    def test_faf_with_out_raises(self):
        with pytest.raises(SyntaxError, match="fire_and_forget"):
            _parse(_base("""
                method m {
                    someip { method_id 0x0001  fire_and_forget }
                    in  { proto Req }
                    out { proto Rsp }
                }
            """))

    def test_async_without_out_raises(self):
        with pytest.raises(SyntaxError, match="asynchronous"):
            _parse(_base("""
                method m {
                    someip { method_id 0x0001  asynchronous }
                    in  { proto Req }
                }
            """))

    def test_sync_without_out_raises(self):
        with pytest.raises(SyntaxError, match="synchronous"):
            _parse(_base("""
                method m {
                    someip { method_id 0x0001  synchronous }
                    in  { proto Req }
                }
            """))

    def test_unknown_someip_key_raises(self):
        with pytest.raises(SyntaxError, match="timeout"):
            _parse(_base("""
                method m {
                    someip { method_id 0x0001  synchronous  timeout 2000 }
                    in  { proto Req }
                    out { proto Rsp }
                }
            """))

    def test_missing_import_raises(self):
        with pytest.raises(SyntaxError, match="import"):
            _parse("""
                interface Svc {
                    service_id = 0x0001
                    instance_id = 0x0001
                    method m {
                        someip { method_id 0x0001  asynchronous }
                        in  { proto Req }
                        out { proto Rsp }
                    }
                }
            """)

    def test_missing_in_valid(self):
        """in{} is optional — a method with only out{} is perfectly valid."""
        m = _parse(_base("""
            method getStatus {
                someip { method_id 0x0001  asynchronous }
                out { proto Rsp }
            }
        """))
        assert m.methods[0].request_message == ""
        assert m.methods[0].response_message == "Rsp"

    def test_empty_proto_block_raises(self):
        with pytest.raises(SyntaxError, match="Empty"):
            _parse(_base("""
                method m {
                    someip { method_id 0x0001  asynchronous }
                    in  { }
                    out { proto Rsp }
                }
            """))

    def test_broadcast_parsed(self):
        m = _parse(_base("""
            broadcast onEvt {
                someip { event_id 0x8001  event_group_id 0x0001 }
                out { proto EvtMsg }
            }
        """))
        bc = m.broadcasts[0]
        assert bc.name == "onEvt" and bc.event_id == 0x8001 and bc.message == "EvtMsg"

    def test_no_payload_async_parsed(self):
        m = _parse(_base("""
            method getStatus {
                someip { method_id 0x0006  asynchronous }
                out { proto StatusResponse }
            }
        """))
        assert m.methods[0].request_message == ""
        assert m.methods[0].kind == MethodKind.ASYNC

    def test_no_payload_sync_parsed(self):
        m = _parse(_base("""
            method getVersion {
                someip { method_id 0x0007  synchronous }
                out { proto VersionResponse }
            }
        """))
        assert m.methods[0].request_message == ""
        assert m.methods[0].kind == MethodKind.SYNC

    def test_no_payload_faf_parsed(self):
        m = _parse(_base("""
            method ping {
                someip { method_id 0x0008  fire_and_forget }
            }
        """))
        assert m.methods[0].request_message  == ""
        assert m.methods[0].response_message == ""
        assert m.methods[0].kind == MethodKind.FIRE_AND_FORGET

    def test_namespace_raises_before_enrich(self):
        m = parse_fidl(EXAMPLE_FIDL)
        assert m.proto_package == ""
        with pytest.raises(RuntimeError, match="proto_package"):
            _ = m.namespace


# ===========================================================================
# Generator / template rendering
# ===========================================================================

class TestGenerator:

    def test_server_files_created(self, tmp_path):
        names = {f.name for f in gen.generate_server(_model(), tmp_path)}
        assert "CalculatorServiceStub.hpp" in names
        assert "CalculatorServiceStub.cpp" in names

    def test_client_files_created(self, tmp_path):
        names = {f.name for f in gen.generate_client(_model(), tmp_path)}
        assert "CalculatorServiceProxy.hpp" in names
        assert "CalculatorServiceProxy.cpp" in names

    def test_generic_api_is_merged(self):
        merged = gen.merge_generic_api(_model())
        names = {m.name for m in merged.methods}
        assert "setTrace" in names
        # Generic is a separate sub-service; its ID is first_user_id & 0xFFF0
        generic_id = merged.sub_services[0].service_id & 0xFFF0
        assert any(ss.service_id == generic_id for ss in merged.sub_services)

    def test_generic_api_rejects_reserved_last_nibble_range(self):
        m = ServiceModel(
            service_name="X",
            major_version=1,
            minor_version=0,
            proto_file="x.proto",
            proto_header="x.pb.h",
            sub_services=[SubService(service_id=0x0104, instance_id=0x0001)],
        )
        with pytest.raises(ValueError, match="reserved last-nibble range"):
            gen.merge_generic_api(m)

    def test_generic_api_rejects_mixed_component_groups(self):
        m = ServiceModel(
            service_name="X",
            major_version=1,
            minor_version=0,
            proto_file="x.proto",
            proto_header="x.pb.h",
            sub_services=[
                SubService(service_id=0x0105, instance_id=0x0001),
                SubService(service_id=0x0215, instance_id=0x0001),
            ],
        )
        with pytest.raises(ValueError, match="different component group"):
            gen.merge_generic_api(m)

    def test_generic_sources_are_materialised(self, tmp_path):
        names = {f.name for f in gen.materialise_generic_sources(tmp_path)}
        assert "generic.fidl" in names
        assert "generic.proto" in names

    def test_generic_sources_can_be_materialised_per_component(self, tmp_path):
        names = {f.name for f in gen.materialise_generic_sources(tmp_path, generic_proto_stem="diag_generic")}
        assert "generic.fidl" in names
        assert "diag_generic.proto" in names
        fidl_text = (tmp_path / "generic" / "generic.fidl").read_text()
        assert "import diag_generic.proto" in fidl_text

    def test_server_hpp_uses_component_specific_generic_include(self, tmp_path):
        model = _model()
        model.generic_proto_stem = "diag_generic"
        gen.generate_server(model, tmp_path)
        h = (tmp_path / "stub" / "CalculatorServiceStub.hpp").read_text()
        assert '#include "proto/diag_generic.pb.h"' in h

    def test_client_hpp_uses_component_specific_generic_include(self, tmp_path):
        model = _model()
        model.generic_proto_stem = "diag_generic"
        gen.generate_client(model, tmp_path)
        h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        assert '#include "proto/diag_generic.pb.h"' in h

    def test_no_generic_omits_generic_headers_and_cmake_source(self, tmp_path):
        model = _model()
        model.generic_enabled = False
        gen.generate_server(model, tmp_path)
        gen.generate_client(model, tmp_path)
        cmake_path = gen.generate_cmake(model, tmp_path, True, True)

        server_h = (tmp_path / "stub" / "CalculatorServiceStub.hpp").read_text()
        client_h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        cmake = cmake_path.read_text()
        assert "generic.pb.h" not in server_h
        assert "generic.pb.h" not in client_h
        assert "GENERIC_PROTO_SRCS" not in cmake

    def test_server_hpp_method_ids(self, tmp_path):
        gen.generate_server(_model(), tmp_path)
        h = (tmp_path / "stub" / "CalculatorServiceStub.hpp").read_text()
        for name in ("ADD", "SUBTRACT", "DIVIDE", "MULTIPLY", "LOG"):
            assert f"METHOD_{name}" in h

    def test_server_hpp_pure_virtuals(self, tmp_path):
        gen.generate_server(_model(), tmp_path)
        h = (tmp_path / "stub" / "CalculatorServiceStub.hpp").read_text()
        assert "virtual void onAddRequest"    in h
        assert "virtual void onDivideRequest" in h
        assert "virtual void onLogRequest"    in h
        assert "= 0;" in h

    def test_server_passes_authenticated_client_id_to_handlers(self, tmp_path):
        gen.generate_server(_model(), tmp_path)
        h = (tmp_path / "stub" / "CalculatorServiceStub.hpp").read_text()
        cpp = (tmp_path / "stub" / "CalculatorServiceStub.cpp").read_text()
        assert "vsomeip::client_t client" in h
        assert "msg->get_client(), std::move(ctx)" in cpp
        assert "request, msg->get_client()" in cpp

    def test_server_callback_reply_guard_is_atomic(self, tmp_path):
        gen.generate_server(_model(), tmp_path)
        h = (tmp_path / "stub" / "CalculatorServiceStub.hpp").read_text()
        assert "std::atomic_bool repliedResult{false}" in h
        assert "repliedResult.exchange(true)" in h

    def test_server_returns_someip_error_for_malformed_request(self, tmp_path):
        gen.generate_server(_model(), tmp_path)
        cpp = (tmp_path / "stub" / "CalculatorServiceStub.cpp").read_text()
        assert "sendErrorResponse(replyState_, msg" in cpp
        assert "response->set_message_type(vsomeip::message_type_e::MT_ERROR)" in cpp

    def test_server_late_reply_does_not_capture_stub_this(self, tmp_path):
        gen.generate_server(_model(), tmp_path)
        cpp = (tmp_path / "stub" / "CalculatorServiceStub.cpp").read_text()
        assert "[replyState = replyState_, msg]" in cpp
        assert "[this, msg]" not in cpp

    def test_server_waits_until_application_is_registered(self, tmp_path):
        gen.generate_server(_model(), tmp_path)
        cpp = (tmp_path / "stub" / "CalculatorServiceStub.cpp").read_text()
        assert "stateCv_.wait_for" in cpp
        assert "registered_" in cpp

    def test_generated_payload_limit_is_enforced_on_both_sides(self, tmp_path):
        model = _model()
        model.max_payload_size = 1234
        gen.generate_server(model, tmp_path)
        gen.generate_client(model, tmp_path)

        server_h = (tmp_path / "stub" / "CalculatorServiceStub.hpp").read_text()
        server_cpp = (tmp_path / "stub" / "CalculatorServiceStub.cpp").read_text()
        client_h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        client_cpp = (tmp_path / "proxy" / "CalculatorServiceProxy.cpp").read_text()
        assert "CalculatorMaxPayloadSize{\n    1234" in server_h
        assert "CalculatorMaxPayloadSize{\n    1234" in client_h
        assert "ReturnStatus::PayloadTooLarge" in server_cpp
        assert "ReturnStatus::PayloadTooLarge" in client_cpp

    # ── Client: async ─────────────────────────────────────────────────────

    def test_client_hpp_async_call(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        assert "ReturnStatus add(" in h
        assert "ReturnStatus subtract(" in h

    def test_client_hpp_async_callbacks(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        assert "virtual void onAddResponse"      in h
        assert "virtual void onSubtractResponse" in h

    def test_client_async_calls_have_default_timeout_and_expiry_worker(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        cpp = (tmp_path / "proxy" / "CalculatorServiceProxy.cpp").read_text()
        add_signature = h.split("ReturnStatus add(", 1)[1].split(");", 1)[0]
        assert "std::chrono::milliseconds timeout = CalculatorDefaultTimeout" in add_signature
        assert "void CalculatorServiceProxy::timeoutLoop()" in cpp
        assert "cb(ReturnStatus::ResponseTimeout, nullptr)" in cpp
        assert "void CalculatorServiceProxy::callbackLoop()" in cpp
        assert "enqueueCallback(" in cpp

    def test_client_hpp_no_async_callback_for_sync(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        assert "onDivideResponse"   not in h
        assert "onMultiplyResponse" not in h

    # ── Client: sync ──────────────────────────────────────────────────────

    def test_client_hpp_sync_single_declaration(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        # Declaration section only — strip the comment block first
        decl_section = h.split("class CalculatorServiceProxy", 1)[-1]
        # One declaration (bool call<M>Sync) — not two overloads
        assert decl_section.count("divide") == 1
        assert decl_section.count("multiply") == 1

    def test_client_hpp_sync_default_arg(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        assert f"{_model().service_name}DefaultTimeout" in h
        assert "std::chrono::milliseconds" in h

    def test_client_hpp_default_timeout_constant(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        assert "CalculatorDefaultTimeout" in h
        assert str(DEFAULT_TIMEOUT_MS) in h

    def test_client_cpp_sync_promise_future(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        cpp = (tmp_path / "proxy" / "CalculatorServiceProxy.cpp").read_text()
        assert "std::promise" in cpp
        assert "wait_for"     in cpp
        assert "future_error" in cpp

    def test_client_cpp_sync_propagates_response_status(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        cpp = (tmp_path / "proxy" / "CalculatorServiceProxy.cpp").read_text()
        assert "std::promise<std::pair<ReturnStatus," in cpp
        assert "promise->set_value({status, std::move(response)})" in cpp
        assert "return status;" in cpp

    def test_client_checks_someip_return_code(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        cpp = (tmp_path / "proxy" / "CalculatorServiceProxy.cpp").read_text()
        assert "msg->get_return_code() == vsomeip::return_code_e::E_OK" in cpp

    def test_client_cpp_no_payload_sync_checks_availability(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        cpp = (tmp_path / "proxy" / "CalculatorServiceProxy.cpp").read_text()
        body = cpp.split("CalculatorServiceProxy::getVersion(", 1)[1]
        body = body.split("ReturnStatus CalculatorServiceProxy::", 1)[0]
        assert "isAvailable(SERVICE_ID_0x1235)" in body

    # ── Client: fire-and-forget ───────────────────────────────────────────

    def test_client_hpp_faf_send(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        assert "ReturnStatus log("  in h

    def test_client_hpp_no_callback_for_faf(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        assert "onLogResponse" not in h

    def test_client_faf_uses_no_return_message_type(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        cpp = (tmp_path / "proxy" / "CalculatorServiceProxy.cpp").read_text()
        assert "create_request(true)" in cpp
        assert "MT_REQUEST_NO_RETURN" in cpp
        assert "create_request(!fire_and_forget)" not in cpp

    def test_client_hpp_no_payload_async_no_request_param(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        # getStatus(timeout) — no request payload parameter
        signature = h.split("ReturnStatus getStatus(", 1)[1].split(");", 1)[0]
        assert "GetStatusRequest" not in signature
        assert "std::chrono::milliseconds timeout = CalculatorDefaultTimeout" in signature

    def test_client_hpp_no_payload_sync_no_request_param(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        # getVersion(out, timeout) — no request parameter
        assert "getVersion(" in h
        assert "GetVersionRequest" not in h

    def test_client_hpp_no_payload_faf_no_params(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        assert "ReturnStatus ping()" in h

    def test_client_cpp_no_payload_faf_checks_availability(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        cpp = (tmp_path / "proxy" / "CalculatorServiceProxy.cpp").read_text()
        body = cpp.split("CalculatorServiceProxy::ping()", 1)[1]
        body = body.split("} // namespace", 1)[0]
        assert "isAvailable(SERVICE_ID_0x1235)" in body

    def test_server_hpp_no_payload_async_no_request_param(self, tmp_path):
        gen.generate_server(_model(), tmp_path)
        # Check only the class body (after class declaration), not the header comment
        body = (tmp_path / "stub" / "CalculatorServiceStub.hpp").read_text()
        body = body.split("class CalculatorServiceStub", 1)[-1]
        assert "onGetStatusRequest(" in body
        # Must not have a GetStatusRequest& parameter in the signature
        assert "const" not in body.split("onGetStatusRequest(")[1].split(")")[0]

    def test_server_hpp_no_payload_faf_no_params(self, tmp_path):
        gen.generate_server(_model(), tmp_path)
        body = (tmp_path / "stub" / "CalculatorServiceStub.hpp").read_text()
        body = body.split("class CalculatorServiceStub", 1)[-1]
        assert "onPingRequest(" in body
        # Ping has no request or response — signature should be just ()
        sig = body.split("onPingRequest(")[1].split(")")[0].strip()
        assert sig == "vsomeip::client_t client"

    # ── Client: broadcasts ────────────────────────────────────────────────

    def test_client_hpp_broadcast_callbacks(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        h = (tmp_path / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        assert "virtual void onOnAccumulatorChanged" in h
        assert "virtual void onOnError"              in h
        assert "virtual void onServiceAvailable"     in h

    def test_client_subscribes_once_per_shared_event_group(self, tmp_path):
        gen.generate_client(_model(), tmp_path)
        cpp = (tmp_path / "proxy" / "CalculatorServiceProxy.cpp").read_text()
        # Calculator has two events in the same event group. Event handlers are
        # registered per event, but the group itself is subscribed only once.
        assert cpp.count("app_->subscribe(") == 1
        assert cpp.count("app_->unsubscribe(") == 1

    # ── CMake ─────────────────────────────────────────────────────────────

    def test_cmake_both(self, tmp_path):
        cmake = gen.generate_cmake(_model(), tmp_path, True, True)
        c = cmake.read_text()
        assert "CalculatorServer" in c and "CalculatorClient" in c
        assert "pkg_check_modules(VSOMEIP3 REQUIRED IMPORTED_TARGET vsomeip3)" in c
        assert "PkgConfig::VSOMEIP3" in c

    def test_cmake_server_only(self, tmp_path):
        cmake = gen.generate_cmake(_model(), tmp_path, True, False)
        c = cmake.read_text()
        assert "CalculatorServer" in c and "CalculatorClient" not in c

    def test_no_jinja_errors(self, tmp_path):
        gen.generate_server(_model(), tmp_path)
        gen.generate_client(_model(), tmp_path)
        gen.generate_cmake(_model(), tmp_path, True, True)


class TestCLI:

    def test_no_generic_timeout_and_payload_options_reach_templates(self, tmp_path):
        output = tmp_path / "generated"
        result = CliRunner().invoke(
            cli_main,
            [
                "--fidl", str(EXAMPLE_FIDL),
                "--proto", str(EXAMPLE_PROTO),
                "--output", str(output),
                "--target", "both",
                "--skip-protoc",
                "--no-generic",
                "--default-timeout", "987",
                "--max-payload-size", "1234",
            ],
        )
        assert result.exit_code == 0, result.output

        server_h = (output / "stub" / "CalculatorServiceStub.hpp").read_text()
        client_h = (output / "proxy" / "CalculatorServiceProxy.hpp").read_text()
        cmake = (output / "CMakeLists.txt").read_text()
        assert not (output / "generic").exists()
        assert "generic.pb.h" not in server_h
        assert "generic.pb.h" not in client_h
        assert "GENERIC_PROTO_SRCS" not in cmake
        assert "CalculatorDefaultTimeout{\n    987" in client_h
        assert "CalculatorMaxPayloadSize{\n    1234" in server_h
        assert "CalculatorMaxPayloadSize{\n    1234" in client_h
