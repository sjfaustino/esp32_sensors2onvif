"""Why a hub does not answer, as far as this PC can tell: used by tools/update_hub.py and tools/watch_hub.py.

    python tools/hub_reach.py 192.168.1.236   # says what it finds

It looks, in this order, at whether this PC reaches its own router, by ping or a connection, as many routers ignore
ping (if neither, the hub may be fine), whether the hub answers ping (its Wi-Fi is up, its web server is not), and whether a board with an ESP32's USB chip is plugged in to this
PC (so its serial log can be read without resetting it). Each is a few seconds at most, and none sends the hub anything
but a ping and a TCP connection.
"""
import ipaddress
import re
import socket
import subprocess
import sys

# USB vendor IDs of the chips an ESP32 board talks through: Espressif's own USB (the S3, C3, C6), WCH's CH34x,
# Silicon Labs' CP210x and FTDI.
USB_VENDORS = {0x303A: 'Espressif', 0x1A86: 'CH34x', 0x10C4: 'CP210x', 0x0403: 'FTDI'}
# Run with no console of its own, as under pyw (tools/watch_hub.py's scheduled task), each command would otherwise
# flash a window of its own on the desktop.
QUIET = {'creationflags': subprocess.CREATE_NO_WINDOW} if sys.platform == 'win32' else {}


def pings(host, tries=2):
    """True when host answers an ICMP echo. Windows' ping succeeds on its own "unreachable", so its TTL is looked for."""
    windows = sys.platform == 'win32'
    args = ['ping', '-n' if windows else '-c', str(tries), '-w' if windows else '-W', '1000' if windows else '1', host]
    try:
        out = subprocess.run(args, capture_output=True, text=True, timeout=tries * 2 + 5, **QUIET).stdout
    except (OSError, subprocess.TimeoutExpired):
        return False
    return 'TTL=' in out.upper()


def port_open(host, port, timeout=3):
    try:
        with socket.create_connection((host, port), timeout=timeout):
            return True
    except OSError:
        return False


def gateway():
    """This PC's default gateway (IPv4), or None when it cannot be read."""
    try:
        if sys.platform == 'win32':
            out = subprocess.run(['route', 'print', '-4', '0.0.0.0'], capture_output=True, text=True, timeout=10,
                                 **QUIET).stdout
            m = re.search(r'^\s*0\.0\.0\.0\s+0\.0\.0\.0\s+(\d+\.\d+\.\d+\.\d+)', out, re.M)
        else:
            out = subprocess.run(['ip', 'route', 'show', 'default'], capture_output=True, text=True, timeout=10).stdout
            m = re.search(r'default via (\d+\.\d+\.\d+\.\d+)', out)
    except (OSError, subprocess.TimeoutExpired):
        return None
    return m.group(1) if m else None


def usb_boards():
    """The serial ports of ESP32-like boards plugged in to this PC, as "COM12 (Espressif)"; None without pyserial."""
    try:
        from serial.tools import list_ports
    except ImportError:
        return None
    return [f'{p.device} ({USB_VENDORS[p.vid]})' for p in list_ports.comports() if p.vid in USB_VENDORS]


def same_network(host, router):
    """Whether host and the router are on one /24, as a hub with a fixed address beside this PC is."""
    try:
        return ipaddress.ip_address(host) in ipaddress.ip_network(router + '/24', strict=False)
    except ValueError:
        return True  # a name, not an address: no telling


def router_answers(router):
    """Whether this PC reaches its router: by ping, or, as many routers ignore ping, by a connection to its web page or
    its name server. Only when neither answers is this PC taken to be off its network."""
    return pings(router) or any(port_open(router, p, timeout=2) for p in (80, 443, 53))


def diagnose(host, port=80):
    """One or two sentences on why the hub at host:port does not answer, for a failure message or a notification."""
    router = gateway()
    if router and not router_answers(router):
        return (f'This PC may be off its own network: its router at {router} answers neither ping nor a connection, so '
                f'the hub may be fine. Check this PC\'s network too.')
    if pings(host):
        if port_open(host, port):
            return (f'The hub answers ping and takes connections on port {port}, but does not answer requests: its web '
                    f'server is stuck or overloaded. Its loop watchdog restarts it if its main loop has stalled.')
        return (f'The hub answers ping but not on port {port}: its Wi-Fi is up, but its web server is not running, or the '
                f'hub is starting.')
    text = f'The hub does not answer ping at {host}: it is off, restarting, or off this network'
    if router and not same_network(host, router):
        text += f' (and {host} is not on this PC\'s network, beside {router})'
    text += ', as on its backup Wi-Fi network.'
    boards = usb_boards()
    if boards:
        text += (f' A board is on this PC\'s USB at {", ".join(boards)}: read its serial log with tools/hub_serial.py, '
                 f'which does not restart it; its heartbeat line gives its address and why it last restarted.')
    elif boards is not None:
        text += (' No ESP32 board is on this PC\'s USB either: if the hub is normally plugged in here, it is unplugged or '
                 'has no power.')
    return text


if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit('usage: python tools/hub_reach.py HOST [PORT]')
    print(diagnose(sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 80))
