#!/usr/bin/env python3
"""Run only the non-modem smoke pair, with bounded startup and shutdown."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--server", type=Path, required=True)
    parser.add_argument("--client", type=Path, required=True)
    parser.add_argument("--config", type=Path, required=True)
    args = parser.parse_args()
    # This runner is automation for simulated calls, never the real NAD server.
    if args.server.stem != "ecall_someip_smoke_server":
        parser.error("--server must be the non-modem ecall_someip_smoke_server")
    env = os.environ.copy()
    env["VSOMEIP_CONFIGURATION"] = str(args.config.resolve())
    env.pop("VSOMEIP_APPLICATION_NAME", None)
    with tempfile.TemporaryFile(mode="w+") as server_log:
        server = subprocess.Popen([str(args.server.resolve())], env=env,
                                  stdout=server_log, stderr=subprocess.STDOUT)
        try:
            # The client waits for service availability; a fixed startup sleep is unnecessary.
            result = subprocess.run([str(args.client.resolve())], env=env, timeout=35)
            if result.returncode:
                server_log.seek(0)
                print(server_log.read())
            return result.returncode
        except subprocess.TimeoutExpired:
            print("SOME/IP smoke timed out")
            server_log.seek(0)
            print(server_log.read())
            return 1
        finally:
            server.terminate()
            try:
                server.wait(timeout=5)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait()


if __name__ == "__main__":
    raise SystemExit(main())
