"""Minimal PINE IPC client for PCSX2 (TCP 127.0.0.1:28011 on Windows).

Protocol: request  = u32 total_size | (u8 opcode | args)*
          response = u32 total_size | u8 status (0 ok, 0xFF fail) | data*
Several commands may be batched in one request; replies are concatenated.
"""
import socket
import struct

OP_READ8, OP_READ16, OP_READ32, OP_READ64 = 0, 1, 2, 3
OP_WRITE8, OP_WRITE16, OP_WRITE32, OP_WRITE64 = 4, 5, 6, 7
OP_VERSION, OP_SAVESTATE, OP_LOADSTATE = 8, 9, 10
OP_TITLE, OP_ID, OP_UUID, OP_GAMEVER, OP_STATUS = 11, 12, 13, 14, 15

# PCSX2 limits (pcsx2/PINE.h): MAX_IPC_SIZE 650000, MAX_IPC_RETURN_SIZE 450000
MAX_REQ = 650000
MAX_RET = 450000

EE_RAM_SIZE = 32 * 1024 * 1024


class PineError(RuntimeError):
    pass


class Pine:
    def __init__(self, host="127.0.0.1", port=28011, timeout=5.0):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def close(self):
        self.sock.close()

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()

    # -- transport ---------------------------------------------------------
    def _recv_exact(self, n):
        buf = bytearray()
        while len(buf) < n:
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise PineError("connection closed")
            buf += chunk
        return bytes(buf)

    def _transact(self, payload: bytes) -> bytes:
        self.sock.sendall(struct.pack("<I", len(payload) + 4) + payload)
        size = struct.unpack("<I", self._recv_exact(4))[0]
        body = self._recv_exact(size - 4)
        if body[0] != 0:
            raise PineError("PINE command failed (status 0x%02X)" % body[0])
        return body[1:]

    # -- scalar memory -----------------------------------------------------
    def read8(self, a):  return self._transact(struct.pack("<BI", OP_READ8, a))[0]
    def read16(self, a): return struct.unpack("<H", self._transact(struct.pack("<BI", OP_READ16, a)))[0]
    def read32(self, a): return struct.unpack("<I", self._transact(struct.pack("<BI", OP_READ32, a)))[0]
    def read64(self, a): return struct.unpack("<Q", self._transact(struct.pack("<BI", OP_READ64, a)))[0]

    def write8(self, a, v):  self._transact(struct.pack("<BIB", OP_WRITE8, a, v & 0xFF))
    def write16(self, a, v): self._transact(struct.pack("<BIH", OP_WRITE16, a, v & 0xFFFF))
    def write32(self, a, v): self._transact(struct.pack("<BII", OP_WRITE32, a, v & 0xFFFFFFFF))
    def write64(self, a, v): self._transact(struct.pack("<BIQ", OP_WRITE64, a, v))

    def read_float(self, a):
        return struct.unpack("<f", struct.pack("<I", self.read32(a)))[0]

    def write_float(self, a, f):
        self.write32(a, struct.unpack("<I", struct.pack("<f", f))[0])

    # -- bulk memory (batched read64) ----------------------------------------
    def read_bytes(self, addr, length):
        """Read an arbitrary range using batched 64-bit reads."""
        start = addr & ~7
        end = (addr + length + 7) & ~7
        per_batch = min(MAX_RET // 8, MAX_REQ // 5) - 16
        out = bytearray()
        a = start
        while a < end:
            n = min(per_batch, (end - a) // 8)
            req = b"".join(struct.pack("<BI", OP_READ64, a + i * 8) for i in range(n))
            out += self._transact(req)
            a += n * 8
        off = addr - start
        return bytes(out[off:off + length])

    def write_bytes(self, addr, data: bytes):
        """Write a range with batched 32-bit writes (addr/len must be 4-aligned)."""
        assert addr % 4 == 0 and len(data) % 4 == 0
        per_batch = MAX_REQ // 9 - 16
        words = struct.unpack("<%dI" % (len(data) // 4), data)
        for i in range(0, len(words), per_batch):
            chunk = words[i:i + per_batch]
            req = b"".join(struct.pack("<BII", OP_WRITE32, addr + (i + j) * 4, w)
                           for j, w in enumerate(chunk))
            self._transact(req)

    def write_floats(self, addr, floats):
        self.write_bytes(addr, struct.pack("<%df" % len(floats), *floats))

    def read_floats(self, addr, n):
        return list(struct.unpack("<%df" % n, self.read_bytes(addr, n * 4)))

    def dump_ram(self):
        return self.read_bytes(0, EE_RAM_SIZE)

    # -- misc --------------------------------------------------------------
    def _string(self, op):
        d = self._transact(bytes([op]))
        n = struct.unpack("<I", d[:4])[0]
        return d[4:4 + n].rstrip(b"\0").decode("utf-8", "replace")

    def title(self):   return self._string(OP_TITLE)
    def game_id(self): return self._string(OP_ID)
    def version(self): return self._string(OP_VERSION)

    def status(self):
        s = struct.unpack("<I", self._transact(bytes([OP_STATUS])))[0]
        return {0: "running", 1: "paused", 2: "shutdown"}.get(s, str(s))

    def save_state(self, slot): self._transact(struct.pack("<BB", OP_SAVESTATE, slot))
    def load_state(self, slot): self._transact(struct.pack("<BB", OP_LOADSTATE, slot))


if __name__ == "__main__":
    import time
    with Pine() as p:
        print("version:", p.version())
        print("title  :", p.title(), "| id:", p.game_id(), "| status:", p.status())
        t = time.time()
        ram = p.dump_ram()
        print("dumped %d bytes in %.2fs" % (len(ram), time.time() - t))
