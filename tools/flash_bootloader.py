#!/usr/bin/env python3
# /// script
# requires-python = ">=3.9"
# dependencies = [
#     "pyserial>=3.5",
# ]
# ///
"""
Flashes application firmware to a Baofeng UV-K6/K63 over the factory
bootloader serial protocol -- see docs/bootloader-protocol.md for the full
wire-format writeup this implementation is based on.

This talks to the *factory bootloader* (the opaque first 8KB of MCU flash,
entered by holding both orange side keys while powering the radio on --
"UPDATE" shown on screen), NOT the CPS/codeplug or flash-programming
protocols implemented in src/CPS/ProgromFlash.c. It is a clean-room
reimplementation of what BFK6_Bootloader.exe speaks on its "Download" path.

Usage:
  uv run tools/flash_bootloader.py firmware.bin
  uv run tools/flash_bootloader.py firmware.bin /dev/ttyUSB0
  uv run tools/flash_bootloader.py firmware.bin COM5 --baud 115200 -v

If the port is omitted, the tool scans connected serial devices for a known
USB-UART chip (CH340, CP210x, FTDI, PL2303 -- the chips commonly used by
programming cables for this radio) and uses it if exactly one is found.
"""

import argparse
import sys
import time

import serial
import serial.tools.list_ports

PACKAGE_HEADER = 0xAA
PACKAGE_END = 0xEF

CMD_HANDSHAKE = 0x01
CMD_UPDATE = 0x03
CMD_UPDATE_DATA_PACKAGES = 0x04
CMD_UPDATE_END = 0x45

ACK_SUCCESS = 0x06

ERROR_MEANINGS = {
    0xE1: "handshake code error",
    0xE2: "data verification error",
    0xE3: "address error",
    0xE4: "flash write error",
    0xE5: "command error",
}

PAGE_SIZE = 1024
REQUEST_TIMEOUT_S = 2.0
MAX_RETRIES = 5

# USB vendor IDs of the UART bridge chips commonly used by programming
# cables for this radio (CH340/CH341, CP210x, FTDI, PL2303).
KNOWN_USB_UART_VIDS = {0x1A86, 0x10C4, 0x0403, 0x067B}

# Specific (vid, pid) pairs for known-good radio cables that don't use a
# generic USB-UART bridge chip, e.g. the AIOC (All-In-One-Cable) open-source
# interface, which enumerates as its own CDC-ACM device under the shared
# pid.codes VID (0x1209) rather than one of the chips above.
KNOWN_USB_UART_VID_PIDS = {(0x1209, 0x7388)}  # AIOC


def detect_port():
    """Return the single serial port matching a known USB-UART chip.

    Raises FlashError if zero or more than one candidate is found, listing
    what was seen so the user can pass a port explicitly instead.
    """
    all_ports = list(serial.tools.list_ports.comports())
    candidates = [
        p
        for p in all_ports
        if p.vid in KNOWN_USB_UART_VIDS or (p.vid, p.pid) in KNOWN_USB_UART_VID_PIDS
    ]

    if len(candidates) == 1:
        port = candidates[0]
        print(f"Auto-detected port: {port.device} ({port.description})")
        return port.device

    if not all_ports:
        raise FlashError(
            "no serial ports found; connect the programming cable and pass "
            "the port explicitly if it's still not detected"
        )

    lines = "\n".join(
        f"  {p.device}  {p.description}"
        + (f"  (vid=0x{p.vid:04X} pid=0x{p.pid:04X})" if p.vid else "")
        for p in all_ports
    )
    if not candidates:
        raise FlashError(
            "no known USB-UART programming cable detected; pass the port "
            f"explicitly. Ports seen:\n{lines}"
        )
    raise FlashError(
        f"multiple possible programming cables found; pass the port "
        f"explicitly. Candidates:\n{lines}"
    )


class FlashError(Exception):
    pass


def crc16_xmodem(data):
    """CRC-16/XMODEM: poly 0x1021, init 0, no final XOR, MSB-first."""
    crc = 0
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            if crc & 0x8000:
                crc = ((crc << 1) ^ 0x1021) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
    return crc


def build_frame(cmd, cmd_args, payload=b""):
    body = bytes([cmd, cmd_args]) + len(payload).to_bytes(2, "big") + payload
    crc = crc16_xmodem(body)
    return bytes([PACKAGE_HEADER]) + body + crc.to_bytes(2, "big") + bytes([PACKAGE_END])


def read_response(ser, deadline):
    """Read one response frame, resyncing on 0xAA, honoring an absolute deadline.

    Returns (cmd, cmd_args) on a CRC-valid frame, or None on timeout / CRC
    failure (both of which the caller treats identically, per the protocol
    doc's documented PC-side behavior).
    """
    # Resync: discard bytes until we see the header, or time out.
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            return None
        ser.timeout = remaining
        b = ser.read(1)
        if not b:
            return None
        if b[0] == PACKAGE_HEADER:
            break

    header = b""
    while len(header) < 4:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            return None
        ser.timeout = remaining
        chunk = ser.read(4 - len(header))
        if not chunk:
            return None
        header += chunk

    cmd, cmd_args, len_hi, len_lo = header
    data_len = (len_hi << 8) | len_lo

    tail_len = data_len + 2 + 1  # payload + crc(2) + PACKAGE_END(1)
    tail = b""
    while len(tail) < tail_len:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            return None
        ser.timeout = remaining
        chunk = ser.read(tail_len - len(tail))
        if not chunk:
            return None
        tail += chunk

    payload = tail[:data_len]
    crc_rx = (tail[data_len] << 8) | tail[data_len + 1]
    # tail[data_len + 2] is PACKAGE_END -- read but never validated, matching
    # the original PC tool's documented behavior.

    body = bytes([cmd, cmd_args]) + data_len.to_bytes(2, "big") + payload
    if crc16_xmodem(body) != crc_rx:
        return None

    return cmd, cmd_args


def send_request(ser, cmd, cmd_args, payload=b"", verbose=False):
    """Send a framed request and wait for its ack, with the documented
    2000ms-per-attempt / 5-retry / resend-verbatim behavior.

    Returns on cmd_args == ACK_SUCCESS. Raises FlashError on a fatal error
    code or after retries are exhausted.
    """
    frame = build_frame(cmd, cmd_args, payload)

    for attempt in range(1, MAX_RETRIES + 2):  # original attempt + 5 retries
        if verbose:
            print(f"  -> cmd=0x{cmd:02X} args=0x{cmd_args:02X} len={len(payload)} "
                  f"(attempt {attempt}/{MAX_RETRIES + 1})", file=sys.stderr)
        ser.write(frame)

        deadline = time.monotonic() + REQUEST_TIMEOUT_S
        response = read_response(ser, deadline)

        if response is None:
            continue  # timeout or bad CRC: retry

        resp_cmd, resp_args = response
        if resp_args == ACK_SUCCESS:
            if verbose:
                print(f"  <- ack cmd=0x{resp_cmd:02X}", file=sys.stderr)
            return

        if resp_cmd in ERROR_MEANINGS:
            if resp_cmd == 0xE2:
                continue  # recoverable: retry
            raise FlashError(
                f"radio reported error 0x{resp_cmd:02X}: {ERROR_MEANINGS[resp_cmd]}"
            )

        # Unrecognized response shape -- treat like a timeout and retry.

    raise FlashError(
        f"no valid ack for cmd=0x{cmd:02X} after {MAX_RETRIES + 1} attempts"
    )


def flash_firmware(port, baud, bin_path, verbose=False):
    with open(bin_path, "rb") as f:
        data = f.read()

    total_packages = -(-len(data) // PAGE_SIZE)  # ceil division
    if total_packages == 0:
        raise FlashError(f"{bin_path} is empty")
    if total_packages > 255:
        print(
            f"warning: firmware is {len(data)} bytes ({total_packages} pages), "
            "which exceeds the 255-page (255KB) limit the original PC tool's "
            "single-byte page-count field can represent; the count sent to the "
            "radio will silently wrap, matching BFK6_Bootloader.exe's own "
            "behavior for wire compatibility -- see docs/bootloader-protocol.md.",
            file=sys.stderr,
        )

    print(f"Opening {port} @ {baud} 8N1...")
    with serial.Serial(port, baudrate=baud, bytesize=8, parity="N", stopbits=1) as ser:
        try:
            ser.dtr = True
            ser.rts = True
        except OSError:
            # Some virtual/loopback serial backends don't support these
            # control lines; the radio doesn't appear to depend on them
            # (see docs/bootloader-protocol.md), so treat this as non-fatal.
            pass

        print("Handshaking with bootloader...")
        send_request(ser, CMD_HANDSHAKE, 0, b"BOOTLOADER", verbose)

        print(f"Announcing {total_packages} page(s)...")
        send_request(
            ser, CMD_UPDATE_DATA_PACKAGES, 0, bytes([total_packages & 0xFF]), verbose
        )

        seq = 0
        offset = 0
        page_num = 0
        while offset < len(data):
            page = data[offset:offset + PAGE_SIZE]
            offset += len(page)
            page_num += 1
            if len(page) < PAGE_SIZE:
                page = page + b"\x00" * (PAGE_SIZE - len(page))

            print(f"  page {page_num}/{total_packages}...", end="", flush=True)
            send_request(ser, CMD_UPDATE, seq, page, verbose)
            print(" ok")
            seq = (seq + 1) & 0xFF

        print("Finalizing...")
        send_request(ser, CMD_UPDATE_END, 0, b"", verbose)

    print("Done.")


def main():
    parser = argparse.ArgumentParser(
        description="Flash firmware to a Baofeng UV-K6/K63 via the factory "
        "bootloader (hold both orange side keys while powering on)."
    )
    parser.add_argument("bin_file", help="Path to the firmware .bin image to flash")
    parser.add_argument(
        "port",
        nargs="?",
        default=None,
        help="Serial port, e.g. /dev/ttyUSB0 or COM5 (default: auto-detect)",
    )
    parser.add_argument(
        "--baud", type=int, default=115200, help="Baud rate (default: 115200)"
    )
    parser.add_argument(
        "-v", "--verbose", action="store_true", help="Log every frame sent/received"
    )
    args = parser.parse_args()

    try:
        port = args.port or detect_port()
        flash_firmware(port, args.baud, args.bin_file, args.verbose)
    except FlashError as e:
        print(f"\nError: {e}", file=sys.stderr)
        sys.exit(1)
    except serial.SerialException as e:
        print(f"\nSerial port error: {e}", file=sys.stderr)
        sys.exit(1)
    except FileNotFoundError as e:
        print(f"\nError: {e}", file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        print("\nAborted.", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
