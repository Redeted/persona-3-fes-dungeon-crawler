"""Minimal ISO 9660 reader (no Joliet/UDF needed for PS2 discs).

  python iso.py game.iso ls [/PATH]
  python iso.py game.iso get /SLUS_216.21 out.elf
"""
import struct
import sys

SECTOR = 2048


class Iso:
    def __init__(self, path):
        self.f = open(path, "rb")
        pvd = self.read(16, SECTOR)
        assert pvd[1:6] == b"CD001", "not ISO9660"
        self.root = self._rec(pvd, 156)

    def read(self, lba, n):
        self.f.seek(lba * SECTOR)
        return self.f.read(n)

    @staticmethod
    def _rec(buf, o):
        ln = buf[o]
        lba, size = struct.unpack_from("<I", buf, o + 2)[0], struct.unpack_from("<I", buf, o + 10)[0]
        flags = buf[o + 25]
        nl = buf[o + 32]
        name = buf[o + 33:o + 33 + nl].decode("ascii", "replace")
        return {"len": ln, "lba": lba, "size": size, "dir": bool(flags & 2), "name": name.split(";")[0]}

    def listdir(self, rec):
        data = self.read(rec["lba"], rec["size"])
        o, out = 0, []
        while o < len(data):
            if data[o] == 0:
                o = (o // SECTOR + 1) * SECTOR
                continue
            r = self._rec(data, o)
            if r["name"] not in ("\x00", "\x01"):
                out.append(r)
            o += r["len"]
        return out

    def lookup(self, path):
        rec = self.root
        for part in [p for p in path.upper().split("/") if p]:
            rec = next((r for r in self.listdir(rec) if r["name"].upper() == part), None)
            if rec is None:
                raise FileNotFoundError(path)
        return rec

    def get(self, path):
        r = self.lookup(path)
        return self.read(r["lba"], r["size"])


if __name__ == "__main__":
    iso = Iso(sys.argv[1])
    cmd = sys.argv[2]
    if cmd == "ls":
        rec = iso.lookup(sys.argv[3]) if len(sys.argv) > 3 else iso.root
        for r in iso.listdir(rec):
            print("%s %10d  lba %8d  %s" % ("d" if r["dir"] else "-", r["size"], r["lba"], r["name"]))
    elif cmd == "get":
        open(sys.argv[4], "wb").write(iso.get(sys.argv[3]))
        print("wrote", sys.argv[4])
