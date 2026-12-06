import os, struct, json, sys
# folder holding the RAM dump (argv[1]) and AtlusScriptTools' ast/fes_common.json (function names)
S = os.environ.get('BFDEC_DIR', '.') + '/'
ram = open(S + sys.argv[1], 'rb').read()
base = int(sys.argv[2], 16)
fns = {}
for x in json.load(open(S + 'ast/fes_common.json', encoding='utf-8-sig')):
    i = x['Index']; i = int(i, 16) if isinstance(i, str) else i
    fns[i] = (x['Name'], len(x.get('Parameters', [])), x.get('ReturnType', 'void'))
n = struct.unpack_from('<I', ram, base + 0x10)[0]
secs = {t: (es, cnt, off) for t, es, cnt, off in (struct.unpack_from('<4I', ram, base + 0x20 + 16 * i) for i in range(n))}
def labels(t):
    es, cnt, off = secs[t]
    return [(ram[base+off+i*es:base+off+i*es+24].split(b'\0')[0].decode('latin1'), struct.unpack_from('<I', ram, base+off+i*es+24)[0]) for i in range(cnt)]
procs, jumps = labels(0), labels(1)
es, cnt, code = secs[2]
jat = {}
for nm, a in jumps: jat.setdefault(a, []).append(nm)
BIN = {14:'+',15:'-',16:'*',17:'/',20:'||',21:'&&',22:'==',23:'!=',24:'<',25:'>',26:'<=',27:'>='}
for name, start in sorted(procs, key=lambda p: p[1]):
    if not any(w == name or (w.endswith('*') and name.startswith(w[:-1])) for w in sys.argv[3:]): continue
    nxt = min([p[1] for p in procs if p[1] > start] + [cnt])
    print('==== %s' % name)
    st = []; reg = 'R'; i = start; ind = '  '
    while i < nxt:
        if i in jat: print('%s:' % jat[i][0])
        op, a = struct.unpack_from('<HH', ram, base + code + 4 * i)
        if op == 0: st.append(str(struct.unpack_from('<i', ram, base + code + 4*(i+1))[0])); i += 2; continue
        if op == 1: st.append('%gf' % struct.unpack_from('<f', ram, base + code + 4*(i+1))[0]); i += 2; continue
        i += 1
        if op == 29: st.append(str((a ^ 0x8000) - 0x8000) if a < 0x8000 or True else str(a))
        elif op == 2: st.append('gI%d' % a)
        elif op == 30: st.append('lI%d' % a)
        elif op == 4: st.append(reg)
        elif op in (5, 32): print(ind + '%s%d = %s' % ('gI' if op == 5 else 'lI', a, st.pop() if st else '?'))
        elif op in BIN:
            b = st.pop() if st else '?'; x = st.pop() if st else '?'
            st.append('(%s %s %s)' % (b, BIN[op], x))   # Atlus order: top op second
        elif op == 18: st.append('-' + (st.pop() if st else '?'))
        elif op == 19: st.append('!' + (st.pop() if st else '?'))
        elif op == 8:
            nm, na, rt = fns.get(a, ('F_%X' % a, 0, 'void'))
            args = [st.pop() if st else '?' for _ in range(na)]
            call = '%s(%s)' % (nm, ', '.join(args))
            if rt and rt != 'void': reg = call
            else: print(ind + call); reg = 'R'
        elif op == 28: print(ind + 'if !%s goto %s' % (st.pop() if st else '?', jumps[a][0]))
        elif op == 13: print(ind + 'goto %s' % jumps[a][0])
        elif op in (11, 12): print(ind + 'call %s' % procs[a][0])
        elif op == 9: print(ind + 'return')
        elif op == 7: pass
        else: print(ind + 'OP%d %d' % (op, a))
        if st and op == 8: pass
