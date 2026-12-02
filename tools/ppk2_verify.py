"""Read a Nordic Power Profiler Kit II over its USB measurement port."""

import argparse
from datetime import datetime
import json
import math
import struct
import sys
import time

from serial import Serial, SerialException
from serial.tools.list_ports import comports


PPK2_USB_ID = (0x1915, 0xC00A)
SAMPLE_RATE_HZ = 100_000
MIN_VOLTAGE_MV = 800
MAX_VOLTAGE_MV = 5000
SOURCE_MODE = 2

START_MEASURING = 0x06
STOP_MEASURING = 0x07
SET_OUTPUT = 0x0C
SET_VOLTAGE = 0x0D
SET_MODE = 0x11
GET_METADATA = 0x19


def find_port(requested_port):
    interfaces = [
        port for port in comports()
        if (port.vid, port.pid) == PPK2_USB_ID
    ]
    if requested_port:
        for port in interfaces:
            if port.device.casefold() == requested_port.casefold():
                return port
        raise RuntimeError(f"{requested_port} is not a detected ppk2 port")

    measurement_ports = [
        port for port in interfaces
        if (port.location or "").endswith((":x.1", ":1.0"))
        or (port.description or "").startswith("nRF Connect USB CDC ACM")
    ]
    if len(measurement_ports) != 1:
        ports = ", ".join(port.device for port in interfaces) or "none"
        raise RuntimeError(f"expected one ppk2 measurement port, found {ports}. specify --port")
    return measurement_ports[0]


def send_command(port, *values):
    packet = bytes(values)
    written = port.write(packet)
    if written != len(packet):
        raise RuntimeError(f"incomplete serial write for command 0x{values[0]:02x}")


def read_metadata(port):
    port.reset_input_buffer()
    send_command(port, GET_METADATA)
    reply = bytearray()
    deadline = time.monotonic() + 2
    while time.monotonic() < deadline:
        waiting = port.in_waiting
        reply.extend(port.read(waiting or 1))
        lines = reply.splitlines()
        if lines and lines[-1] == b"END" and reply.endswith(b"\n"):
            metadata = {}
            for line in lines[:-1]:
                key, separator, value = line.decode("ascii").partition(":")
                if not separator:
                    raise RuntimeError("malformed ppk2 metadata")
                metadata[key] = value.strip()
            return metadata
    raise RuntimeError("no complete ppk2 metadata reply")


def current_coefficients(metadata):
    if int(metadata["mode"]) != SOURCE_MODE:
        raise RuntimeError("current conversion requires source meter mode")
    voltage_v = int(metadata["VDD"]) / 1000
    coefficients = []
    for index in range(5):
        resistance, gs, gi, offset, slope, intercept, gain = (
            float(metadata[f"{name}{index}"]) for name in ("R", "GS", "GI", "O", "S", "I", "UG")
        )
        coefficients.append((
            offset, 1.8 / (163840 * resistance), gs, gi,
            slope * voltage_v + intercept, gain * 1_000_000,
        ))
    return coefficients


def measure(port, metadata, seconds, settle_seconds):
    coefficients = current_coefficients(metadata)
    requested_samples = round(seconds * SAMPLE_RATE_HZ)
    settle_samples = round(settle_seconds * SAMPLE_RATE_HZ)
    target = requested_samples + settle_samples
    count = 0
    total = 0.0
    minimum = math.inf
    maximum = -math.inf
    previous_counter = None
    counter_gaps = 0
    remainder = b""
    deadline = time.monotonic() + seconds + settle_seconds + 5

    port.reset_input_buffer()
    try:
        send_command(port, START_MEASURING)
        while count < target:
            if time.monotonic() >= deadline:
                raise RuntimeError(f"timed out after receiving {count} of {target} samples")
            size = min(16384, (target - count) * 4)
            block = remainder + port.read(size - len(remainder))
            aligned_size = len(block) - len(block) % 4
            remainder = block[aligned_size:]
            for (word,) in struct.iter_unpack("<I", block[:aligned_size]):
                count += 1
                if count <= settle_samples:
                    continue
                range_index = (word >> 14) & 7
                if range_index >= len(coefficients):
                    raise RuntimeError(f"invalid ppk2 current range {range_index}")
                counter = (word >> 18) & 63
                if previous_counter is not None and (counter - previous_counter) % 64 != 1:
                    counter_gaps += 1
                previous_counter = counter
                offset, scale, gs, gi, correction, gain = coefficients[range_index]
                adc = (word & 0x3FFF) * 4
                signal = (adc - offset) * scale
                current_ua = gain * (signal * (gs * signal + gi) + correction)
                total += current_ua
                minimum = min(minimum, current_ua)
                maximum = max(maximum, current_ua)
    finally:
        send_command(port, STOP_MEASURING)
        time.sleep(0.05)

    return {
        "samples": requested_samples,
        "sample_rate_hz": SAMPLE_RATE_HZ,
        "window_seconds": requested_samples / SAMPLE_RATE_HZ,
        "counter_gaps": counter_gaps,
        "average_ua": round(total / requested_samples, 6),
        "min_ua": round(minimum, 6),
        "max_ua": round(maximum, 6),
    }


def power_test(port, args):
    voltage_mv = args.voltage_mv
    try:
        send_command(port, SET_OUTPUT, 0)
        send_command(port, SET_MODE, SOURCE_MODE)
        send_command(port, SET_VOLTAGE, voltage_mv >> 8, voltage_mv & 255)
        # The firmware can still report the previous setpoint just after a write.
        deadline = time.monotonic() + 3
        while True:
            configured = read_metadata(port)
            mode = int(configured["mode"])
            readback_mv = int(configured["VDD"])
            if mode == SOURCE_MODE and readback_mv == voltage_mv:
                break
            if time.monotonic() >= deadline:
                raise RuntimeError(f"source setup did not match: mode {mode}, vdd {readback_mv} mv")
            time.sleep(0.1)

        off_before = measure(port, configured, args.seconds, args.settle_seconds)
        send_command(port, SET_OUTPUT, 1)
        on = measure(port, configured, args.seconds, args.settle_seconds)
        send_command(port, SET_OUTPUT, 0)
        off_after = measure(port, configured, args.seconds, args.settle_seconds)
    finally:
        send_command(port, SET_OUTPUT, 0)

    return {
        "requested_voltage_mv": voltage_mv,
        "readback_voltage_mv": readback_mv,
        "readback_mode": mode,
        "off_before": off_before,
        "on": on,
        "off_after": off_after,
        "final_output_command": "off",
    }


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", help="ppk2 measurement port, e.g. com56")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("probe", help="read ppk2 metadata")
    measurement = commands.add_parser("measure", help="measure with the existing source meter settings")
    power = commands.add_parser("power-test", help="set source voltage, measure off/on/off and finish off")
    power.add_argument(
        "--voltage-mv", type=int, required=True, metavar="800..5000",
        help="output setpoint in mv, within the load's voltage rating",
    )
    for command in (measurement, power):
        command.add_argument("--seconds", type=float, default=1.0, help="measurement window per phase, from 0.01 to 60 seconds")
        command.add_argument("--settle-seconds", type=float, default=0.1, help="initial samples to skip per phase, from 0 to 10 seconds")
    args = parser.parse_args()
    if args.command == "power-test" and not MIN_VOLTAGE_MV <= args.voltage_mv <= MAX_VOLTAGE_MV:
        parser.error(f"--voltage-mv must be in the range {MIN_VOLTAGE_MV}..{MAX_VOLTAGE_MV}")
    if args.command != "probe":
        if not 0.01 <= args.seconds <= 60:
            parser.error("--seconds must be in the range 0.01..60")
        if not 0 <= args.settle_seconds <= 10:
            parser.error("--settle-seconds must be in the range 0..10")
    return args


def main():
    args = parse_args()
    try:
        device = find_port(args.port)
        with Serial(device.device, 9600, timeout=0.2, write_timeout=1) as port:
            metadata = read_metadata(port)
            result = {
                "recorded_at": datetime.now().astimezone().isoformat(timespec="seconds"),
                "port": device.device,
                "serial_number": device.serial_number,
                "initial_voltage_mv": int(metadata["VDD"]),
                "initial_mode": int(metadata["mode"]),
                "hardware_code": int(metadata["HW"]),
            }
            if args.command == "measure":
                result["measurement"] = measure(port, metadata, args.seconds, args.settle_seconds)
            elif args.command == "power-test":
                result["power_test"] = power_test(port, args)
    except (SerialException, RuntimeError, ValueError, KeyError, ZeroDivisionError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    print(json.dumps(result, indent=2, allow_nan=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
