#!/usr/bin/env python3
"""Exercise ESP8266 GPIO, GPIO status, GPIO16, IOMUX and UART0 arena bridges."""
import argparse
import os
import socket
import struct
import subprocess
import tempfile
import threading
import time
from multiprocessing import shared_memory

ARENA_SIZE = 120
SIM_READ = 1
SIM_WRITE = 2
GPIO = 0x60000300
GPIO_OUT = 0x00
GPIO_ENABLE = 0x0C
GPIO_IN = 0x18
IOMUX = 0x60000800
RTC = 0x60000700
UART0 = 0x60000000
UART_FIFO = 0x00
UART_STATUS = 0x1C
UART_RX_EVENT = 1 << 5


def merged_e9_firmware():
    # Model an eboot flash sector followed by a one-segment Arduino-style app.
    image = bytearray(b"\xff" * 0x1000)
    image[0] = 0xe9
    app = bytearray(b"\xe9\x01\x00\x00")
    app += struct.pack("<I", 0x40000000)
    app += struct.pack("<II", 0x40000000, 4)
    app += b"\x00\x00\x00\x00"
    return bytes(image + app)


class QTest:
    def __init__(self, sock):
        self.sock = sock
        self.file = sock.makefile("rwb", buffering=0)

    def command(self, command):
        self.file.write(command.encode("ascii") + b"\n")
        try:
            response = self.file.readline().decode("ascii", errors="replace").strip()
        except socket.timeout as error:
            raise TimeoutError(f"QTest timed out waiting for {command}") from error
        if not response.startswith("OK"):
            raise RuntimeError(f"QTest command failed: {command}: {response}")
        return response

    def read32(self, address):
        return int(self.command(f"readl 0x{address:x}").split()[-1], 0)

    def write32(self, address, value):
        self.command(f"writel 0x{address:x} 0x{value & 0xffffffff:x}")


class BridgePeer(threading.Thread):
    def __init__(self, shm):
        super().__init__(daemon=True)
        self.shm = shm
        self.stopping = False
        self.writes = []

    def _get(self, offset):
        return struct.unpack_from("<Q", self.shm.buf, offset)[0]

    def _set(self, offset, value):
        struct.pack_into("<Q", self.shm.buf, offset, value)

    def run(self):
        while not self.stopping:
            action = self._get(48)
            if not action:
                time.sleep(0.0001)
                continue

            address = self._get(24)
            value = self._get(16)
            if action == SIM_WRITE:
                self.writes.append((address, value))
            elif action == SIM_READ:
                if address == 0x318:
                    result = getattr(self, "gpio_input", 0)
                elif address == 0x78c:
                    result = (getattr(self, "gpio_input", 0) >> 16) & 1
                else:
                    result = 0
                self._set(16, result)
                self._set(56, SIM_READ)

            self._set(48, 0)
            self._set(0, 0)

    def wait_write(self, address, value, timeout=3):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if (address, value) in self.writes:
                self.writes.remove((address, value))
                return
            time.sleep(0.001)
        raise TimeoutError(
            f"shared write 0x{address:x}=0x{value:x} was not observed; "
            f"writes={self.writes!r}"
        )


def connect_qtest(path, process):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        if process.poll() is not None:
            output = process.communicate()[0].decode(errors="replace")
            raise RuntimeError("QEMU exited before QTest connected:\n" + output[-3000:])
        client = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            client.connect(path)
            return client
        except OSError:
            client.close()
            time.sleep(0.05)
    raise TimeoutError("timed out waiting for QTest socket")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--qemu", default="build2/app-xtensa/qemu-system-xtensa")
    args = parser.parse_args()
    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    qemu = os.path.join(repo, args.qemu)
    if not os.path.isfile(qemu):
        print(f"FAIL: QEMU binary not found: {qemu}")
        return 1

    firmware = tempfile.NamedTemporaryFile(suffix=".bin", delete=False)
    firmware.write(merged_e9_firmware())
    firmware.close()
    shm_name = f"esp8266_bridge_{os.getpid()}"
    socket_path = os.path.join(tempfile.gettempdir(), f"esp8266_qtest_{os.getpid()}.sock")
    shm = shared_memory.SharedMemory(name=shm_name, create=True, size=ARENA_SIZE)
    peer = BridgePeer(shm)
    process = None
    client = None
    try:
        peer.start()
        process = subprocess.Popen(
            [qemu, shm_name, "qemu-system-xtensa", "-machine", "esp8266-simul",
             "-kernel", firmware.name, "-icount", "shift=0", "-S",
             "-display", "none", "-serial", "none", "-qtest",
             f"unix:{socket_path},server=on,wait=off"],
            cwd=repo, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, bufsize=0,
        )
        client = connect_qtest(socket_path, process)
        client.settimeout(10)
        qtest = QTest(client)

        # Standard GPIO output and direction are forwarded as complete register
        # state to SimulIDE, including W1TS/W1TC register operations.
        qtest.write32(GPIO + GPIO_ENABLE, 1 << 2)
        assert qtest.read32(GPIO + GPIO_ENABLE) == 1 << 2
        peer.wait_write(0x30c, 1 << 2)
        qtest.write32(GPIO + GPIO_OUT, 1 << 2)
        peer.wait_write(0x300, 1 << 2)
        qtest.write32(GPIO + 0x04, 1 << 3)
        peer.wait_write(0x300, (1 << 2) | (1 << 3))

        # GPIO interrupt status uses write-one set/clear registers at 0x20/0x24.
        qtest.write32(GPIO + 0x20, 0x5)
        assert qtest.read32(GPIO + 0x1C) == 0x5
        qtest.write32(GPIO + 0x24, 0x1)
        assert qtest.read32(GPIO + 0x1C) == 0x4
        assert qtest.read32(GPIO + 0x20) == 0
        qtest.write32(GPIO + 0x1C, 0xFFFF)
        assert qtest.read32(GPIO + 0x1C) == 0x4

        # IO_MUX register writes are preserved for guest readback and bridged.
        iomux_value = 0x81
        qtest.write32(IOMUX + 0x38, iomux_value)
        peer.wait_write(0x838, iomux_value)
        assert qtest.read32(IOMUX + 0x38) == iomux_value

        # GPIO16 uses the ESP8266 RTC GPIO register block.
        qtest.write32(RTC + 0x74, 1)
        peer.wait_write(0x774, 1)
        qtest.write32(RTC + 0x68, 1)
        peer.wait_write(0x768, 1)

        peer.gpio_input = 1 << 4
        assert qtest.read32(GPIO + GPIO_IN) == 1 << 4
        peer.gpio_input = 1 << 16
        assert qtest.read32(RTC + 0x8c) & 1

        # UART0 TX uses the same normalized register bridge. The simulated
        # receive-event slot delivers a byte into the guest UART FIFO.
        qtest.write32(UART0 + UART_FIFO, ord("Q"))
        peer.wait_write(0x000, ord("Q"))
        struct.pack_into("<Q", shm.buf, 32, 34)
        struct.pack_into("<Q", shm.buf, 40, (ord("R") << 8) | UART_RX_EVENT)
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            if qtest.read32(UART0 + UART_STATUS) & 0x3ff:
                break
            time.sleep(0.001)
        else:
            raise TimeoutError("UART0 RX byte did not reach the guest FIFO")
        assert qtest.read32(UART0 + UART_FIFO) == ord("R")

        print("PASS: ESP8266 GPIO/status, GPIO16, IOMUX and UART0 shared-arena bridge")
        return 0
    except Exception as error:
        print(f"FAIL: {error}")
        if process is not None and process.poll() is not None:
            try:
                print(process.communicate()[0].decode(errors="replace")[-3000:])
            except ValueError:
                pass
        return 1
    finally:
        peer.stopping = True
        if peer.is_alive():
            peer.join(timeout=1)
        if client is not None:
            client.close()
        if process is not None and process.poll() is None:
            process.terminate()
            try:
                process.communicate(timeout=3)
            except subprocess.TimeoutExpired:
                process.kill()
                process.communicate(timeout=3)
        if os.path.exists(socket_path):
            os.unlink(socket_path)
        shm.close()
        shm.unlink()
        os.unlink(firmware.name)


if __name__ == "__main__":
    raise SystemExit(main())
