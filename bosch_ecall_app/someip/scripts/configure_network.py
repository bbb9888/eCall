#!/usr/bin/env python3
"""Create separate NAD and remote-client configs without guessed addresses."""
import argparse
import ipaddress
import json
from pathlib import Path


def unicast(value):
    address = ipaddress.IPv4Address(value)
    if address.is_unspecified or address.is_multicast or address.is_loopback or int(address) == 0xFFFFFFFF:
        raise argparse.ArgumentTypeError("Use the device's Ethernet unicast IPv4 address")
    return str(address)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--nad-ip", type=unicast, required=True)
    parser.add_argument("--client-ip", type=unicast, required=True)
    parser.add_argument("--client-app", choices=["ECallManualTestClient", "ECallClient"],
                        default="ECallManualTestClient")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.nad_ip == args.client_ip:
        parser.error("NAD and remote client must have different IPv4 addresses")
    templates = Path(__file__).resolve().parents[1] / "config"
    replacements = {"@NAD_UNICAST_IP@": args.nad_ip,
                    "@CLIENT_UNICAST_IP@": args.client_ip,
                    "@CLIENT_ROUTING_APP@": args.client_app}
    args.output.mkdir(parents=True, exist_ok=True)
    for name in ("vsomeip-nad", "vsomeip-client"):
        content = (templates / (name + ".json.in")).read_text(encoding="utf-8")
        for key, value in replacements.items():
            content = content.replace(key, value)
        target = args.output / (name + ".json")
        target.write_text(json.dumps(json.loads(content), indent=2) + "\n", encoding="utf-8")
        print(target)


if __name__ == "__main__":
    main()
