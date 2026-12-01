# Development document review

Reviewed against the supplied Quectel AG590E/AG590H eCall V1.2.0, Voice V1.1.0,
(U)SIM V1.1.0, Audio V1.0.11 and Cellular Network V1.1.4 guides, plus the Bosch
FYP proposal dated 2026-02-25.

Implemented findings:

- Quectel APIs are never called directly from Voice/eCall callbacks. Callback
  work now uses a non-blocking queue lock, as required by eCall guide section
  4.2 and the IVS test notes (printed pages 29 and 25).
- Voice initialization retries for 30 seconds, matching Voice guide section
  4.3.1 (printed page 16).
- `QL_VOICE_ECALL_EVENT_FAIL_IVS_RESET_TIMEOUT` is treated as successful IVS
  reset, matching eCall guide section 4.3.7.3 (printed page 40).
- NG PULL MSD responses and automatic PSAP-requested updates execute on the
  worker, outside callbacks, following the eCall PULL flows.
- The server exposes start, cancel, status and vehicle/MSD update operations,
  plus state, MSD, voice and fault events over reliable SOME/IP.

EVK integration conditions:

- The application must start after `mcm-core.service`; the SIM, network and
  Voice guides identify it as the common modem service dependency.
- NG TEST needs the test URN provisioned in the SIM. IMS registration alone is
  insufficient.
- Audio/PCM routing and codec must be verified on the actual EVK hardware.
- End-to-end PUSH/PULL verification needs an eCall-capable PSAP test endpoint.
  A regular telephone call verifies voice connectivity only.
- The Bosch objective includes EN 16062, EN 16072, EN 17184 and EN 17240.
  Passing software unit tests is not a certification claim for those standards.

