"""Reads the hub's serial log over its USB cable without restarting it, and sends it a command: the way back when the
hub cannot be reached over the network.

    python tools/hub_serial.py                          # listen for 70 s on the one ESP32 board plugged in
    python tools/hub_serial.py --port COM12 --for 20    # a port of its own, for 20 s
    python tools/hub_serial.py --send swap-networks     # the main and backup Wi-Fi networks the other way round

Opening a serial port usually pulses its DTR and RTS lines, which on most ESP32 boards reset the chip: the hub would
restart, and what it was doing would be lost. These lines are set low before the port opens, so it does not. The
heartbeat, once a few seconds, gives the hub's address, Wi-Fi network, signal and why it last restarted. A line naming
a password is left out. Needs pyserial (pip install pyserial).
"""
import argparse
import sys
import time

from hub_reach import usb_boards

try:
    import serial
except ImportError:
    sys.exit('needs pyserial: pip install pyserial')


def listen(port, seconds, out):
    """Prints each line the hub writes in the time given. Bytes that are not text, as while the board starts, are shown
    as replacement characters, not stopped on."""
    got, end = b'', time.time() + seconds
    while time.time() < end:
        got += port.read(4096)
        *lines, got = got.split(b'\n')
        for line in lines:
            show(line, out)
    if got:
        show(got, out)


def show(raw, out):
    line = raw.decode('utf-8', errors='replace').strip()
    if not line or ('password' in line.lower() and ('=' in line or ':' in line)):
        return
    out.write(line + '\n')
    out.flush()


def main():
    p = argparse.ArgumentParser(description="Read the hub's serial log without restarting it, and send it a command.")
    p.add_argument('--port', help='the serial port, such as COM12 or /dev/ttyUSB0 (default: the one ESP32 board plugged in)')
    p.add_argument('--for', dest='seconds', type=float, default=70, help='seconds to listen (default 70)')
    p.add_argument('--send', help='a command to send after a few seconds, such as swap-networks')
    args = p.parse_args()
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')

    name = args.port
    if not name:
        boards = usb_boards()
        if boards is None:
            sys.exit('needs pyserial: pip install pyserial')
        if len(boards) != 1:
            sys.exit(f'{"no ESP32 board" if not boards else "several boards"} on this computer\'s USB'
                     f'{": " + ", ".join(boards) if boards else ""}; name one with --port')
        name = boards[0].split(' ')[0]

    port = serial.Serial()
    port.port, port.baudrate, port.timeout = name, 115200, 0.5
    port.dtr = port.rts = False  # before opening: so opening does not reset the board
    port.open()
    try:
        if args.send:
            listen(port, 3, sys.stdout)
            sys.stdout.write(f'>>> {args.send}\n')
            port.write((args.send + '\n').encode())
            port.flush()
        listen(port, args.seconds, sys.stdout)
    finally:
        port.close()


if __name__ == '__main__':
    main()
