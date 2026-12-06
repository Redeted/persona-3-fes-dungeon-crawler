"""Unified PCSX2 memory link.

Prefers the PCSX2-MCP DebugServer (JSON over TCP :21512, multi-client) because
PINE (:28011) only serves one client at a time and the MCP server usually holds
it. Falls back to PINE if the DebugServer is not reachable.

    from emu import connect
    m = connect()
    m.read_bytes(addr, n); m.write_bytes(addr, data); m.read_floats(addr, n) ...
"""
import json
import socket
import struct
import time

EE_RAM_SIZE = 32 * 1024 * 1024


class MemMixin:
    def read32(self, a):
        return struct.unpack("<I", self.read_bytes(a, 4))[0]

    def write32(self, a, v):
        self.write_bytes(a, struct.pack("<I", v & 0xFFFFFFFF))

    def read_floats(self, a, n):
        return list(struct.unpack("<%df" % n, self.read_bytes(a, 4 * n)))

    def write_floats(self, a, fs):
        self.write_bytes(a, struct.pack("<%df" % len(fs), *fs))

    def dump_ram(self, start=0, end=EE_RAM_SIZE, progress=False):
        out = bytearray()
        step = self.MAX_READ
        for a in range(start, end, step):
            out += self.read_bytes(a, min(step, end - a))
            if progress and (a // step) % 64 == 0:
                print("  dump %3d%%" % (100 * (a - start) // (end - start)), end="\r")
        return bytes(out)


# This process paused the VM and has not resumed it yet. Module-level, so it survives reconnects: when a call
# timed out between pause_sync and resume (keeper, 2026-11-08), every later pause_sync saw "already paused"
# (= someone else's pause) and nobody ever resumed: the game sat paused. release_own_pause() fixes that.
_OWN_PAUSE = False


def release_own_pause(m):
    """Resume a pause this process left behind. Call only outside pause/write sections (keeper loop top).
    Returns True if it resumed. A pause made by the user (PCSX2 menu/hotkey) is not ours and is kept."""
    if _OWN_PAUSE and m.status().get("paused"):
        m.resume()
        return True
    return False


class DebugLink(MemMixin):
    MAX_READ = 65536

    def __init__(self, host="127.0.0.1", port=21512, timeout=10.0):
        self.addr = (host, port)
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.f = self.sock.makefile("rb")

    def close(self):
        self.f.close()
        self.sock.close()

    def call(self, cmd, **params):
        params["cmd"] = cmd
        self.sock.sendall((json.dumps(params) + "\n").encode())
        line = self.f.readline()
        if not line:
            raise ConnectionError("DebugServer closed connection")
        r = json.loads(line)
        if not r.get("ok"):
            raise RuntimeError("DebugServer %s failed: %s" % (cmd, r))
        return r

    def read_bytes(self, a, n):
        out = bytearray()
        while n > 0:
            k = min(n, self.MAX_READ)
            out += bytes.fromhex(self.call("read_memory", address=a, length=k)["hex"])
            a += k
            n -= k
        return bytes(out)

    def write_bytes(self, a, data):
        step = 32768
        for i in range(0, len(data), step):
            self.call("write_memory", address=a + i, data=data[i:i + step].hex())

    def status(self):
        return self.call("status")["data"]

    def pause(self):
        """2026-11-08: one PCSX2 session's DebugServer paused at once but never answered 'pause' (a fresh PCSX2
        answers in < 0.01 s). That session later hung on a savestate save (sending pause on throwaway sockets
        did not help; restart PCSX2 if keeper logs show 'pause: no reply'). Short timeout: on no reply the
        link is desynced, so reconnect in place; the VM is usually paused anyway (pause_sync polls)."""
        global _OWN_PAUSE
        _OWN_PAUSE = True                  # set first: even a failed call may have paused
        self.sock.settimeout(3.0)
        try:
            self.call("pause")
        except socket.timeout:
            print("pause: no reply from the DebugServer (restart PCSX2 if this repeats)", flush=True)
            self.close()
            self.sock = socket.create_connection(self.addr, timeout=10.0)
            self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            self.f = self.sock.makefile("rb")
        finally:
            self.sock.settimeout(10.0)

    def resume(self):
        global _OWN_PAUSE
        self.call("resume")
        _OWN_PAUSE = False

    def pause_sync(self):
        """Pause and wait until the VM really is paused (+ a few frames' margin); returns True if it already was.
        Code writes from this (DebugServer) thread race the EE recompiler unless the VM is stopped: PCSX2 died
        twice on 2026-11-07 ("[EE] Impossible block clearing failure"; a silent crash in a keeper swap)."""
        if self.status().get("paused"):
            return True
        self.pause()
        t = time.time()
        while not self.status().get("paused") and time.time() - t < 2.0:
            time.sleep(0.01)
        time.sleep(0.05)
        return False

    def code_write(self, a, data):
        """write_bytes for executable memory (game code, our modules): only while paused"""
        was = self.pause_sync()
        try:
            self.write_bytes(a, data)
        finally:
            if not was:
                self.resume()

    def disassemble(self, a, count=20):
        return self.call("disassemble", address=a, count=count)

    def evaluate(self, expr):
        return self.call("evaluate", expression=expr)


class PineLink(MemMixin):
    MAX_READ = 400000

    def __init__(self):
        from pine import Pine
        self.p = Pine()

    def close(self):
        self.p.close()

    def read_bytes(self, a, n):
        return self.p.read_bytes(a, n)

    def write_bytes(self, a, data):
        self.p.write_bytes(a, data)

    def status(self):
        return {"paused": self.p.status() == "paused"}

    def pause(self):
        raise NotImplementedError("PINE cannot pause")

    resume = pause


def dump_ram_fast(start=0, end=EE_RAM_SIZE, conns=8):
    """RAM copy over several DebugServer connections in parallel (it is multi-client; 64 KB per read):
    32 MB in ~1 s instead of ~5 s. Not paused: callers must tolerate a running game."""
    from concurrent.futures import ThreadPoolExecutor
    links = [DebugLink() for _ in range(conns)]
    span = 0x100000
    parts = list(range(start, end, span))
    def job(i):
        a = parts[i]
        return links[i % conns].read_bytes(a, min(span, end - a))
    try:
        with ThreadPoolExecutor(conns) as ex:
            return b"".join(ex.map(job, range(len(parts))))
    finally:
        for l in links: l.close()


def connect(prefer="debug"):
    order = [DebugLink, PineLink] if prefer == "debug" else [PineLink, DebugLink]
    err = None
    for cls in order:
        try:
            return cls()
        except OSError as e:
            err = e
    raise ConnectionError("no PCSX2 link available: %s" % err)


if __name__ == "__main__":
    import time
    m = connect()
    print(type(m).__name__, m.status())
    t = time.time()
    ram = m.dump_ram(progress=True)
    print("dumped %d bytes in %.1fs" % (len(ram), time.time() - t))


def pine_call(op, payload=b"", port=28011):
    """One PINE request on a fresh socket, closed right after (PINE serves one client at a time: a client that
    keeps its socket open, like the PCSX2 MCP server did, blocks every other one)."""
    import struct as _s
    s = socket.create_connection(("127.0.0.1", port), timeout=10)
    try:
        s.sendall(_s.pack("<IB", 5 + len(payload), op) + payload)
        hdr = s.recv(5)
        if len(hdr) < 5 or hdr[4] != 0:
            raise RuntimeError("PINE op %d failed: %r" % (op, hdr))
        n = _s.unpack_from("<I", hdr)[0] - 5            # reply = u32 size (incl. header), u8 result, data
        out = b""
        while len(out) < n:
            k = s.recv(n - len(out))
            if not k: break
            out += k
        return out
    finally:
        s.close()


def load_state(slot):
    """Load savestate slot. Never while the debugger sits in a break (resume first): see BUILDING.md."""
    pine_call(0x0A, bytes([slot]))


def save_state(slot):
    pine_call(0x09, bytes([slot]))


def dbg(m, cmd, **kw):
    """Breakpoint / memcheck add+remove only with the VM really paused: removing a memcheck while the EE ran reset
    the recompiler mid-block and killed PCSX2 (2026-11-07), same race as unpaused code writes."""
    was = m.pause_sync()
    try:
        return m.call(cmd, **kw)
    finally:
        if not was: m.resume()
