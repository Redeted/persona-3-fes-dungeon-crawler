"""Plan / apply a party de-level (allies only) on the live game. usage: delevel.py plan|apply SEED"""
import os, sys, struct, random, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from emu import connect
m = connect()
GP = 0x007D2CF0
T = m.read32(GP - 0x48C0)          # party persona level-up records, 0x26E each from pid 0xC0
EXPT = m.read32(GP - 0x48BC)       # party exp curves, 0x188 per char idx, u32 from level 2
HPT = 0x005DC1B4                   # base max HP/SP: [level*44 + id*4] u16 HP, u16 SP
NAMES = {2:'Yukari',3:'Aigis',4:'Mitsuru',5:'Junpei',6:'Fuuka',7:'Akihiko',8:'Ken',9:'Shinjiro',10:'Koromaru'}
mode = sys.argv[1]; rnd = random.Random(int(sys.argv[2]) if len(sys.argv) > 2 else 1)
plan = []
for cid in (2,3,4,5,7,8,9,10):
    blk = 0x00833948 + cid*0x364
    P = blk + 0xDC
    p = bytearray(m.read_bytes(P, 0x34))
    pid = struct.unpack_from('<H', p, 2)[0]; lv = p[4]
    if not (0xC0 <= pid < 0xE0) or lv < 2: continue
    rec = m.read_bytes(T + (pid-0xC0)*0x26E, 0x26E)
    idx = struct.unpack_from('<H', rec, 0)[0]
    L = rnd.randint(70, 76)
    if L >= lv: continue
    st = list(p[0x1C:0x21])
    for k in range(L+1, lv+1):
        for i in range(5): st[i] -= rec[0x7A + 5*k + i]
    exp = m.read32(EXPT + (idx-2)*0x188 + (L-2)*4)
    sk = list(struct.unpack_from('<8H', p, 0xC))
    learn = []
    o = 4
    while o + 4 <= 0x7A:
        ll, ty, s = struct.unpack_from('<BBH', rec, o)
        if ll == 0 and s == 0: break
        learn.append((ll, ty, s)); o += 4
    changes = []
    for ll, ty, s in reversed(learn):
        if ll <= L: continue
        if ty == 1 and s in sk: sk[sk.index(s)] = 0; changes.append('-%X@%d' % (s, ll))
        elif ty == 2 and s not in sk and 0 in sk: sk[sk.index(0)] = s; changes.append('+%X@%d' % (s, ll))
    nz = [s for s in sk if s]; sk = nz + [0]*(8-len(nz))
    hp, spv = struct.unpack('<HH', m.read_bytes(HPT + L*44 + cid*4, 4))
    hp99, sp99 = struct.unpack('<HH', m.read_bytes(HPT + lv*44 + cid*4, 4))
    cur = struct.unpack('<HH', m.read_bytes(blk + 0xC, 4))
    plan.append(dict(cid=cid, name=NAMES[cid], pid=pid, lv=lv, L=L, stats=list(p[0x1C:0x21]), new=st, exp=exp,
                     skills_old=[hex(s) for s in struct.unpack_from('<8H', p, 0xC)], skills=[hex(s) for s in sk],
                     changes=changes, hpsp_base=(hp, spv), hpsp_base99=(hp99, sp99), cur=cur))
    if mode == 'apply':
        assert all(0 < x < 100 for x in st)
        p[4] = L; struct.pack_into('<I', p, 8, exp); p[0x1C:0x21] = bytes(st); struct.pack_into('<8H', p, 0xC, *sk)
        m.write_bytes(P, bytes(p))
        m.write_bytes(blk + 0xC, struct.pack('<HH', min(cur[0], hp), min(cur[1], spv)))
for d in plan: print(json.dumps(d))
