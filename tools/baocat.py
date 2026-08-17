#!/usr/bin/env python3
"""
Command-line client for the UV-K6/K63 CAT control protocol implemented in
src/CPS/CatControl.c.

The radio accepts ASCII command lines over the same USART1 connection used
for CPS/codeplug programming (115200 8N1), framed as '$' + command +
CR/LF -- see CatUartRxByte()/CatProcessLine() in CatControl.c. Frames are
intercepted ahead of the CPS handshake detector in
CheckProgromMode() (src/CPS/ProgromFlash.c), so CAT and CPS can share the
same cable without conflict.

Currently supported commands (mirrors CatControl.c exactly):
  F[A|B]         Get the given VFO's (or the active VFO's, if omitted) receive
                 frequency, in Hz.
  F[A|B]<freq>   Set the given VFO's (or the active VFO's) receive frequency,
                 in Hz. Only works while that side is in VFO mode (not channel
                 mode); the radio replies "ERR" otherwise.
  P[A|B]         Get the given VFO's (or the active VFO's) TX power: 0 = HIGH,
                 1 = LOW.
  P[A|B]<0|1>    Set the given VFO's (or the active VFO's) TX power.
  V              Get the active VFO, "A" or "B".
  VA / VB        Set the active VFO.

Usage:
  # Read the current frequency:
  python3 tools/baocat.py -f

  # Set the frequency. Accepts whole Hz, MHz as a decimal, or the common
  # "kHz-shorthand" ham notation (a bare integer under 1,000,000 is treated
  # as kHz, matching how repeater/simplex frequencies are usually written):
  python3 tools/baocat.py -f 145090000    # Hz
  python3 tools/baocat.py -f 145.09       # MHz
  python3 tools/baocat.py -f 145090       # kHz shorthand -> 145.090 MHz

  # Read/set VFO B's frequency without touching the active VFO:
  python3 tools/baocat.py -f --side B
  python3 tools/baocat.py -f 145.500 --side B

  # Read/set TX power (also affected by --side):
  python3 tools/baocat.py -x
  python3 tools/baocat.py -x LOW
  python3 tools/baocat.py -x HIGH --side A

  # Read/switch the active VFO:
  python3 tools/baocat.py -a
  python3 tools/baocat.py -a B

  # Different cable / non-default port:
  python3 tools/baocat.py -p /dev/ttyUSB0 -f

No third-party dependencies -- talks to the serial device directly via
termios, since pyserial may not be installed.
"""
import argparse
import os
import select
import sys
import termios
import time

DEFAULT_PORT = "/dev/ttyACM0"
DEFAULT_BAUD = 115200
DEFAULT_TIMEOUT = 1.0

# Sentinel distinguishing "-f" (query) from "-f <value>" (set) in argparse.
QUERY = object()


def open_serial(port, baud=DEFAULT_BAUD):
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY)

    speed_attr = f"B{baud}"
    if not hasattr(termios, speed_attr):
        os.close(fd)
        sys.exit(f"error: unsupported baud rate {baud}")
    speed = getattr(termios, speed_attr)

    cc = [0] * len(termios.tcgetattr(fd)[-1])
    cc[termios.VMIN] = 0
    cc[termios.VTIME] = 0

    # iflag, oflag, cflag, lflag, ispeed, ospeed, cc -- fully raw, 8N1, no
    # flow control, receiver enabled, ignore modem control lines.
    attrs = [
        0,
        0,
        termios.CS8 | termios.CLOCAL | termios.CREAD,
        0,
        speed,
        speed,
        cc,
    ]
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    return fd


def drain(fd, duration=0.15):
    """Discard any bytes already waiting -- leftovers from a prior command
    (e.g. an unread reply) would otherwise get glued onto the next one."""
    deadline = time.monotonic() + duration
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            return
        ready, _, _ = select.select([fd], [], [], remaining)
        if not ready:
            return
        if not os.read(fd, 4096):
            return


def send_command(fd, line, timeout=DEFAULT_TIMEOUT):
    drain(fd)
    os.write(fd, line.encode("ascii"))

    buf = b""
    deadline = time.monotonic() + timeout
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            break
        ready, _, _ = select.select([fd], [], [], remaining)
        if not ready:
            break
        chunk = os.read(fd, 256)
        if not chunk:
            break
        buf += chunk
        if buf.endswith(b"\r\n"):
            break

    return buf.decode("ascii", errors="replace").strip()


def parse_freq_arg(raw):
    text = raw.strip()
    if "." in text:
        return round(float(text) * 1_000_000)

    value = int(text)
    # Bare integers under 1,000,000 are almost always meant as kHz (e.g.
    # "145090" for 145.090 MHz); anything larger is already whole Hz.
    return value * 1000 if value < 1_000_000 else value


def cmd_get_freq(fd, side, timeout):
    resp = send_command(fd, f"$F{side or ''}\r\n", timeout)
    if not resp.isdigit():
        sys.exit(f"error: unexpected response from radio: {resp!r}")
    hz = int(resp)
    print(f"{hz} Hz ({hz / 1_000_000:.6f} MHz)")


def cmd_set_freq(fd, side, freq_arg, timeout):
    hz = parse_freq_arg(freq_arg)
    resp = send_command(fd, f"$F{side or ''}{hz}\r\n", timeout)
    if resp != "OK":
        sys.exit(
            f"error: radio replied {resp!r} "
            "(is the target VFO in VFO mode, not channel mode?)"
        )
    print(f"OK - set to {hz} Hz ({hz / 1_000_000:.6f} MHz)")


POWER_NAME_TO_CODE = {"HIGH": "0", "LOW": "1"}
POWER_CODE_TO_NAME = {"0": "HIGH", "1": "LOW"}


def parse_power_arg(raw):
    name = raw.strip().upper()
    if name not in POWER_NAME_TO_CODE:
        sys.exit(f"error: power must be HIGH or LOW, got {raw!r}")
    return POWER_NAME_TO_CODE[name]


def cmd_get_power(fd, side, timeout):
    resp = send_command(fd, f"$P{side or ''}\r\n", timeout)
    if resp not in POWER_CODE_TO_NAME:
        sys.exit(f"error: unexpected response from radio: {resp!r}")
    print(POWER_CODE_TO_NAME[resp])


def cmd_set_power(fd, side, power_arg, timeout):
    code = parse_power_arg(power_arg)
    resp = send_command(fd, f"$P{side or ''}{code}\r\n", timeout)
    if resp != "OK":
        sys.exit(f"error: radio replied {resp!r}")
    print(f"OK - set to {POWER_CODE_TO_NAME[code]}")


def cmd_get_active_vfo(fd, timeout):
    resp = send_command(fd, "$V\r\n", timeout)
    if resp not in ("A", "B"):
        sys.exit(f"error: unexpected response from radio: {resp!r}")
    print(resp)


def cmd_set_active_vfo(fd, vfo_arg, timeout):
    vfo = vfo_arg.strip().upper()
    if vfo not in ("A", "B"):
        sys.exit(f"error: active VFO must be A or B, got {vfo_arg!r}")
    resp = send_command(fd, f"$V{vfo}\r\n", timeout)
    if resp != "OK":
        sys.exit(f"error: radio replied {resp!r}")
    print(f"OK - active VFO is now {vfo}")


def main():
    parser = argparse.ArgumentParser(
        description="CAT control client for the UV-K6/K63 firmware's CatControl.c protocol.",
    )
    parser.add_argument(
        "-p", "--port", default=DEFAULT_PORT,
        help=f"serial device (default: {DEFAULT_PORT})",
    )
    parser.add_argument(
        "-b", "--baud", type=int, default=DEFAULT_BAUD,
        help=f"baud rate (default: {DEFAULT_BAUD})",
    )
    parser.add_argument(
        "-t", "--timeout", type=float, default=DEFAULT_TIMEOUT,
        help=f"seconds to wait for a reply (default: {DEFAULT_TIMEOUT})",
    )
    parser.add_argument(
        "-f", "--freq", nargs="?", const=QUERY, default=None, metavar="FREQ",
        help="get the frequency (no value), or set it (Hz, MHz decimal, or kHz shorthand)",
    )
    parser.add_argument(
        "-x", "--power", nargs="?", const=QUERY, default=None, metavar="HIGH|LOW",
        help="get the TX power (no value), or set it to HIGH or LOW",
    )
    parser.add_argument(
        "-a", "--vfo", nargs="?", const=QUERY, default=None, metavar="A|B",
        help="get the active VFO (no value), or switch to A or B",
    )
    parser.add_argument(
        "--side", choices=("A", "B"), default=None,
        help="VFO to target for -f/--freq and -x/--power (default: the active VFO)",
    )
    args = parser.parse_args()

    if args.freq is None and args.power is None and args.vfo is None:
        parser.error("nothing to do -- pass -f, -x, or -a")

    fd = open_serial(args.port, args.baud)
    try:
        if args.freq is not None:
            if args.freq is QUERY:
                cmd_get_freq(fd, args.side, args.timeout)
            else:
                cmd_set_freq(fd, args.side, args.freq, args.timeout)
        if args.power is not None:
            if args.power is QUERY:
                cmd_get_power(fd, args.side, args.timeout)
            else:
                cmd_set_power(fd, args.side, args.power, args.timeout)
        if args.vfo is not None:
            if args.vfo is QUERY:
                cmd_get_active_vfo(fd, args.timeout)
            else:
                cmd_set_active_vfo(fd, args.vfo, args.timeout)
    finally:
        os.close(fd)


if __name__ == "__main__":
    main()
