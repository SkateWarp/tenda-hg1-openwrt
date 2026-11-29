"""Run the raw serial probe on a local pseudo-terminal and check the returned bytes."""

import hashlib
import json
import os
from pathlib import Path
import pty
import select
import subprocess
import tempfile
import termios


BLOCK_SIZE = 1024
BLOCK_COUNT = 64
TAIL = bytes.fromhex("00 0d 0a ff ff 11 13 1a 04 18")


def block_bytes(index):
    block = bytearray([0xA5, 0]) * (BLOCK_SIZE // 2)
    for position in range(BLOCK_SIZE // 2):
        block[2 * position + 1] = (position + index) & 255
    block[-len(TAIL):] = TAIL
    assert len(set(block)) == 256
    return bytes(block)


class Terminal:
    def __init__(self, fd):
        self.fd = fd
        self.buffer = bytearray()

    def receive(self):
        if not select.select([self.fd], [], [], 5)[0]:
            raise TimeoutError("Timed out waiting for probe")
        incoming = os.read(self.fd, 4096)
        if not incoming:
            raise EOFError("Probe closed the PTY")
        self.buffer.extend(incoming)

    def read_block(self):
        while len(self.buffer) < BLOCK_SIZE:
            self.receive()
        block = bytes(self.buffer[:BLOCK_SIZE])
        del self.buffer[:BLOCK_SIZE]
        return block

    def read_marker(self, marker):
        while marker not in self.buffer:
            if len(self.buffer) > 4096:
                raise ValueError("Marker missing from probe")
            self.receive()
        del self.buffer[:self.buffer.index(marker) + len(marker)]

    def write(self, data):
        while data:
            data = data[os.write(self.fd, data):]


def exercise(binary, inject_error):
    master, slave = pty.openpty()
    try:
        saved = termios.tcgetattr(slave)
        proc = subprocess.Popen([str(binary)], stdin=slave, stdout=slave, stderr=slave)
        try:
            stream = Terminal(master)
            digest = hashlib.sha256()
            stream.read_marker(b"WIRE-READY\n")
            for index in range(BLOCK_COUNT):
                block = stream.read_block()
                if block != block_bytes(index):
                    raise ValueError(f"Mismatch in probe-to-host block {index}")
                digest.update(block)
                if inject_error and index == 3:
                    stream.write(bytes([block[0] ^ 1]) + block[1:])
                    break
                stream.write(block)
            expected = 3 if inject_error else BLOCK_COUNT
            stream.read_marker(f"WIRE-RESULT {expected}/{BLOCK_COUNT}".encode("ascii"))
            assert proc.wait(timeout=3) == int(inject_error)
            assert termios.tcgetattr(slave) == saved
            return {"matched_blocks": expected, "restored_terminal": True,
                    "sha256": None if inject_error else digest.hexdigest()}
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
    finally:
        os.close(master)
        os.close(slave)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="hg1-tty-") as work:
        binary = Path(work, "raw-tty")
        subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        str(Path(__file__).with_name("raw-tty.c")), "-o", str(binary)], check=True)
        print(json.dumps({"complete": exercise(binary, False),
                          "corrupt_fourth_return": exercise(binary, True)}, indent=2))
