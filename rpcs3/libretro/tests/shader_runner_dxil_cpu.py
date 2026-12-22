#!/usr/bin/env python3
# Runs the vertex stages of the shader cases (`make d3d11-shader-cases`) as DXIL
# on the CPU and holds what they write to what Vulkan captured of them.
#
# Each stage's bytecode is made DXIL (dxil_bitcode, built with a data layout a
# current LLVM reads), llvm-dis turns the bitcode into LLVM IR, the dx.op calls
# that return a struct are given bodies in IR that call into
# shader_runner_dxil_cpu.c, where the others are, and clang makes a program of
# the lot. A stage that reads a texture is not run: no sampler is written here.
#
#   python3 shader_runner_dxil_cpu.py <the cases' directory> [a case's name...]
import glob, os, re, struct, subprocess, sys
import tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
T2L = HERE + '/dxil_bitcode'
W = tempfile.mkdtemp(prefix='dxil_cpu_')
def r32(d, o): return struct.unpack_from('<I', d, o)[0]
def sig(dx, tag):
    n = r32(dx, 28)
    for i in range(n):
        off = r32(dx, 32 + 4 * i)
        if dx[off:off+4] == tag:
            base = off + 8; cnt = r32(dx, base); out = []
            for k in range(cnt):
                e = base + 8 + 24 * k
                name = dx[base + r32(dx, e):].split(b'\0')[0].decode()
                out.append((name, r32(dx, e + 4), r32(dx, e + 12), r32(dx, e + 16), dx[e + 20]))
            return out
    return []
def four(name, ret, kind, call, args, decl):
    t = 'float' if kind == 'f' else 'i32'
    s = f"define {ret} @{name}({decl}) {{\n  %b = alloca [5 x i32]\n  store i32 0, ptr %b\n  %b4 = getelementptr i32, ptr %b, i32 4\n  store i32 0, ptr %b4\n"
    s += call
    n = args
    prev = 'undef'
    for k in range(n):
        ty = t if k < 4 else 'i32'
        s += f"  %g{k} = getelementptr i32, ptr %b, i32 {k}\n  %v{k} = load {ty}, ptr %g{k}\n  %r{k} = insertvalue {ret} {prev}, {ty} %v{k}, {k}\n"
        prev = f"%r{k}"
    return s + f"  ret {ret} {prev}\n}}\n"
H = "  %p = extractvalue %dx.types.Handle %h, 0\n"
SHIMS = {
 'dx.op.createHandle': "define %dx.types.Handle @dx.op.createHandle(i32 %o, i8 %k, i32 %id, i32 %reg, i1 %nu) {\n  %k32 = zext i8 %k to i32\n  %s = shl i32 %k32, 16\n  %e = or i32 %s, %reg\n  %e1 = add i32 %e, 1\n  %z = zext i32 %e1 to i64\n  %p = inttoptr i64 %z to ptr\n  %h = insertvalue %dx.types.Handle undef, ptr %p, 0\n  ret %dx.types.Handle %h\n}\n",
 'dx.op.cbufferLoadLegacy.f32': four('dx.op.cbufferLoadLegacy.f32', '%dx.types.CBufRet.f32', 'f', H + "  call void @rt_cb(ptr %p, i32 %row, ptr %b)\n", 4, 'i32 %o, %dx.types.Handle %h, i32 %row'),
 'dx.op.cbufferLoadLegacy.i32': four('dx.op.cbufferLoadLegacy.i32', '%dx.types.CBufRet.i32', 'i', H + "  call void @rt_cb(ptr %p, i32 %row, ptr %b)\n", 4, 'i32 %o, %dx.types.Handle %h, i32 %row'),
 'dx.op.bufferLoad.f32': four('dx.op.bufferLoad.f32', '%dx.types.ResRet.f32', 'f', H + "  call void @rt_buf(ptr %p, i32 %i, ptr %b, i32 1)\n", 5, 'i32 %o, %dx.types.Handle %h, i32 %i, i32 %w'),
 'dx.op.bufferLoad.i32': four('dx.op.bufferLoad.i32', '%dx.types.ResRet.i32', 'i', H + "  call void @rt_buf(ptr %p, i32 %i, ptr %b, i32 0)\n", 5, 'i32 %o, %dx.types.Handle %h, i32 %i, i32 %w'),
 'dx.op.getDimensions': four('dx.op.getDimensions', '%dx.types.Dimensions', 'i', H + "  call void @rt_dims(ptr %p, ptr %b)\n", 4, 'i32 %o, %dx.types.Handle %h, i32 %m'),
 'dx.op.binaryWithTwoOuts.i32': four('dx.op.binaryWithTwoOuts.i32', '%dx.types.twoi32', 'i', "  call void @rt_two(i32 %o, i32 %x, i32 %y, ptr %b)\n", 2, 'i32 %o, i32 %x, i32 %y'),
 'dx.op.binaryWithCarryOrBorrow.i32': "define %dx.types.i32c @dx.op.binaryWithCarryOrBorrow.i32(i32 %o, i32 %x, i32 %y) {\n  %b = alloca [2 x i32]\n  call void @rt_two(i32 %o, i32 %x, i32 %y, ptr %b)\n  %v0 = load i32, ptr %b\n  %g1 = getelementptr i32, ptr %b, i32 1\n  %v1 = load i32, ptr %g1\n  %c = icmp ne i32 %v1, 0\n  %r0 = insertvalue %dx.types.i32c undef, i32 %v0, 0\n  %r1 = insertvalue %dx.types.i32c %r0, i1 %c, 1\n  ret %dx.types.i32c %r1\n}\n",
}
DECL = "declare void @rt_cb(ptr, i32, ptr)\ndeclare void @rt_buf(ptr, i32, ptr, i32)\ndeclare void @rt_dims(ptr, ptr)\ndeclare void @rt_two(i32, i32, i32, ptr)\n"
def differ(a, b, tol):
    if a == b: return False
    x = struct.unpack('<f', a)[0]; y = struct.unpack('<f', b)[0]
    if x != x and y != y: return False
    sc = max(abs(x), abs(y), 1.0)
    return not (abs(x - y) <= sc * tol)
same = bad = skipped = 0; why = {}
files = sorted(glob.glob(sys.argv[1] + '/*.d3dcase'))
only = sys.argv[2:] 
for fn in files:
    d = open(fn, 'rb').read(); name = os.path.basename(fn)[:-8]
    if only and name not in only: continue
    flags = r32(d, 36)
    if not flags & 2: continue
    fs_len, vs_len, cc, nres, nblocks, has_push, drawn_len = struct.unpack_from('<7I', d, 8)
    tol = 1/1024 if flags & 1 else 1e-4
    at = 52; res = [struct.unpack_from('<BBBBBB2x4I', d, at + 24 * i) for i in range(nres)]; at += 24 * nres
    seed_len = nblocks * 16384 + 128 + drawn_len; seeds = at; at += 3 * seed_len
    dx = d[at:at + fs_len]
    def skip(w):
        global skipped
        skipped += 1; why[w] = why.get(w, 0) + 1
    if any(r[0] == 4 for r in res): skip('a texture'); continue
    for f in glob.glob(W + '/*'): os.remove(f)
    open(W + '/c.dxbc', 'wb').write(dx)
    r = subprocess.run([T2L, W, W + '/c.dxbc'], capture_output=True, text=True)
    if not os.path.exists(W + '/0000.bc'): bad += 1; print(name, 'not converted:', r.stderr.strip()[:120]); continue
    if subprocess.run(['llvm-dis', W + '/0000.bc', '-o', W + '/c.ll']).returncode: bad += 1; print(name, 'llvm-dis'); continue
    ll = re.sub(r'@main\b', '@shader_main', open(W + '/c.ll').read())
    add = DECL
    for nm, text in SHIMS.items():
        pat = re.compile(r'^declare [^\n]*@' + re.escape(nm) + r'\([^\n]*\n', re.M)
        if pat.search(ll): ll = pat.sub('', ll); add += text
    open(W + '/c2.ll', 'w').write(ll + add)
    r = subprocess.run(['clang', '-O1', '-w', W + '/c2.ll', HERE + '/shader_runner_dxil_cpu.c', '-lm', '-o', W + '/c.exe'], capture_output=True, text=True)
    if r.returncode:
        m = re.search(r"undefined reference to `([^']*)'", r.stderr)
        if m: skip('calls ' + m.group(1)); continue
        bad += 1; print(name, 'clang:', r.stderr.strip().split('\n')[0][:160]); continue
    isg = sig(dx, b'ISGN'); osg = sig(dx, b'OSGN')
    kinds = [1 if s[0] == 'SV_VertexID' else 2 if s[0] == 'SV_InstanceID' else 0 for s in isg]
    obase = []; written = [0] * 72
    for (nm, idx, ct, reg, mask) in osg:
        start = 0
        while mask and not (mask >> start) & 1: start += 1
        n = bin(mask).count('1')
        if nm == 'SV_Position':
            obase.append(0)
            for k in range(4): written[k] = 1
        elif nm == 'TEXCOORD' and idx < 17:
            obase.append(4 + 4 * idx)   # the capture has a location's components from its first
            for k in range(n): written[4 + 4 * idx + k] = 1 if ct == 3 else 2
        else: obase.append(-1)
    blob = struct.pack('<I', nres) + b''.join(struct.pack('<4I', x[0], x[7], x[5], x[3]) for x in res)
    blob += struct.pack('<2I', nblocks, has_push) + struct.pack('<I', len(kinds)) + struct.pack('<%dI' % len(kinds), *kinds)
    blob += struct.pack('<I', len(obase)) + struct.pack('<%di' % len(obase), *obase)
    for s in range(3):
        o = seeds + s * seed_len
        blob += d[o:o + nblocks * 16384 + 128]
    open(W + '/c.in', 'wb').write(blob)
    r = subprocess.run([W + '/c.exe', W + '/c.in'], capture_output=True, timeout=60)
    if r.returncode or len(r.stdout) != 3 * 4 * 288:
        if r.returncode == 3: skip('needs ' + r.stderr.decode().strip()); continue
        bad += 1; print(name, 'run failed', r.returncode, r.stderr[:100]); continue
    msg = None
    for s in range(3):
        exp = d[seeds + s * seed_len + nblocks * 16384 + 128:][:1152]; got = r.stdout[s * 1152:(s + 1) * 1152]
        for v in range(4):
            for k in range(72):
                a = got[v * 288 + k * 4:][:4]; b = exp[v * 288 + k * 4:][:4]
                if not written[k]: continue
                if (differ(a, b, tol) if written[k] == 1 else a != b):
                    msg = msg or 'set %d vertex %d word %d: %s here, %s on Vulkan (%g, %g)' % (s, v, k, a.hex(), b.hex(), struct.unpack('<f', a)[0], struct.unpack('<f', b)[0])
    if msg: bad += 1; print(name, 'DIFFERS', msg)
    else: same += 1
print('%d the same, %d not, %d not run' % (same, bad, skipped), why)
import shutil
shutil.rmtree(W, ignore_errors=True)
sys.exit(1 if bad else 0)
