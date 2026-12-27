# license:BSD-3-Clause
"""pySerial's vpmu:// ports: a FAST serial port of an MPF game, as VPMU's link to its FAST board.

MPF opens each FAST port with pySerial's serial_for_url, so a port named vpmu://<bus> (net, exp, rgb, seg) comes
here once vpmu_mpf.py has put this package on pySerial's handler list. The port is a TCP connection to 127.0.0.1,
where VPMU's FAST library (or its bench) listens for that bus: VPMU_FAST_LINKS gives the addresses
("NET=127.0.0.1:<port>;RGB=...") and VPMU_FAST_TOKEN the token whose "<token> <BUS>" first line proves the link is
the game VPMU started (src/fast/fast_pinmame.cpp). After that line the bytes are the game's and the board's, as on
the serial port; settings (baud rate and the rest) mean nothing on a link.
"""

import os
import socket

from serial.serialutil import SerialException
from serial.urlhandler import protocol_socket


def _bus(url):
    return url.split('://', 1)[-1].strip('/').upper()


class Serial(protocol_socket.Serial):
    """A FAST bus's link to VPMU."""

    def from_url(self, url):
        """The link's address, from VPMU_FAST_LINKS."""
        bus = _bus(url)
        links = {}
        for item in os.environ.get('VPMU_FAST_LINKS', '').split(';'):
            if '=' in item:
                name, address = item.split('=', 1)
                links[name.strip().upper()] = address.strip()
        if bus not in links:
            raise SerialException(f'VPMU has no FAST {bus} link for this game (VPMU_FAST_LINKS)')
        host, _, port = links[bus].rpartition(':')
        try:
            return host, int(port)
        except ValueError as e:
            raise SerialException(f'VPMU_FAST_LINKS: {bus}={links[bus]} is not host:port') from e

    @property
    def out_waiting(self):
        """Bytes written but not yet sent: none.

        pySerial-asyncio's Windows transport asks before each write. A socket's write sends what the system takes
        and says how much (pySerial-asyncio keeps the rest itself), so nothing waits in the port.
        """
        return 0

    def open(self):
        """Connect, then say which game's bus this is."""
        super().open()
        hello = f"{os.environ.get('VPMU_FAST_TOKEN', '')} {_bus(self.portstr)}\n".encode('ascii')
        try:
            self._socket.setblocking(True)
            self._socket.sendall(hello)
            self._socket.setblocking(False)
        except OSError as e:
            self.close()
            raise SerialException(f'Could not open port {self.portstr}: {e}') from e
