#!/usr/bin/env python3
"""Makes rpcs3/libretro/souls_shaders_table.h from Dark Souls' and Demon's Souls'
shader archives: the Filter shaders the core's enhancements change, each known
by the hash of its instructions (souls_shaders.c), with the constants each
enhancement changes.

  souls_shaders_table.py --ds <frpg_filter.shaderbnd.dcx> --des <ds_filter.shaderbnd> > souls_shaders_table.h

Dark Souls keeps frpg_filter.shaderbnd.dcx in dvdbnd.bdt; Demon's Souls ships
ds_filter.shaderbnd (or its .dcx) loose. Either form is read."""
import argparse, struct, sys, zlib

def undcx(d):
    if d[:4] != b'DCX\0':
        return d
    kind = d[d.find(b'DCP\0') + 4:d.find(b'DCP\0') + 8]
    a = d.find(b'DCA\0')
    dca = struct.unpack('>I', d[a + 4:a + 8])[0]
    if kind == b'DFLT':
        return zlib.decompress(d[a + 8:])
    e = a + 8  # EgdT: chunks of raw deflate
    n = struct.unpack('>I', d[e + 0x1c:e + 0x20])[0]
    out = bytearray()
    for b in range(n):
        _, off, size, comp = struct.unpack('>IIII', d[e + 0x24 + b * 16:e + 0x34 + b * 16])
        chunk = d[a + dca + off:a + dca + off + size]
        out += zlib.decompress(chunk, -15) if comp == 1 else chunk
    return bytes(out)

def bnd3(d):
    assert d[:4] == b'BND3', 'not a BND3 archive'
    n = struct.unpack('>I', d[0x10:0x14])[0]
    for i in range(n):
        e = d[0x20 + i * 0x18:0x38 + i * 0x18]
        size, off = struct.unpack('>II', e[4:12])
        no = struct.unpack('>I', e[16:20])[0]
        name = d[no:d.index(b'\0', no)].decode('latin1').replace('\\', '/').split('/')[-1]
        yield name, d[off:off + size]

def sw(v):
    return ((v << 16) | (v >> 16)) & 0xffffffff

def program(blob):
    """The fragment ucode, and its slots as {byte offset of a constant: slot}"""
    cg = struct.unpack('>I', blob[4:8])[0]
    c = blob[cg:]
    size, uoff = struct.unpack('>II', c[24:32])
    n = struct.unpack('>H', blob[8:10])[0]
    slots = {}
    for i in range(n):
        slot, off = struct.unpack('>II', blob[0x20 + i * 8:0x28 + i * 8])
        slots[off] = slot
    return c[uoff:uoff + size], slots

def constants(u):
    """Byte offsets of the embedded constants, and their values"""
    out = {}
    i = 0
    while i + 16 <= len(u):
        w = [sw(x) for x in struct.unpack('>4I', u[i:i + 16])]
        end = w[0] & 1
        i += 16
        if any((s & 3) == 2 for s in w[1:]):
            out[i] = [struct.unpack('>f', struct.pack('>I', sw(struct.unpack('>I', u[i + 4 * k:i + 4 * k + 4])[0])))[0] for k in range(4)]
            i += 16
        if end:
            break
    return out

def shash(u):
    h = 0xcbf29ce484222325
    i = 0
    while i + 16 <= len(u):
        w = [sw(x) for x in struct.unpack('>4I', u[i:i + 16])]
        for b in u[i:i + 16]:
            h = ((h ^ b) * 0x100000001b3) & 0xffffffffffffffff
        i += 32 if any((s & 3) == 2 for s in w[1:]) else 16
    return h

# feature, op, mask, value: SOULS_SET values, SOULS_SCALE (bloom) has none
DOF, BLUR, VIGNETTE, GRADE, BLOOM = 'SOULS_DOF_OFF', 'SOULS_CAMERA_BLUR_OFF', 'SOULS_VIGNETTE_OFF', 'SOULS_GRADE_OFF', '0'
BY_SLOT = {
    'Fil_Dof':        {0x42: (DOF, 'SET', 0xf, (0, 0, 0, 0)), 0x43: (DOF, 'SET', 0xf, (1, 1, 1, 1))},
    'Fil_CameraBlur': {0x39: (BLUR, 'SET', 0x1, (0, 0, 0, 0))},
    'Fil_HDR':        {0x44: (VIGNETTE, 'SET', 0x1, (0, 0, 0, 0)), 0x38: (BLOOM, 'SCALE', 0x1, (0, 0, 0, 0))},
    # Dark Souls' mix: bloom weight from P38.x to P47.y by the bloom image's alpha, so both scale
    'Fil_HDR_ColAdj': {0x44: (VIGNETTE, 'SET', 0x1, (0, 0, 0, 0)), 0x38: (BLOOM, 'SCALE', 0x1, (0, 0, 0, 0)),
                       0x47: (BLOOM, 'SCALE', 0x2, (0, 0, 0, 0)),
                       0x3e: (GRADE, 'SET', 0x7, (1, 0, 0, 0)), 0x3f: (GRADE, 'SET', 0x7, (0, 1, 0, 0)),
                       0x40: (GRADE, 'SET', 0x7, (0, 0, 1, 0)), 0x41: (GRADE, 'SET', 0x7, (0, 0, 0, 0))},
}

def overrides(game, name, u, slots):
    out = []
    for off, slot in sorted(slots.items()):
        if slot in BY_SLOT.get(name, {}):
            out.append((off,) + BY_SLOT[name][slot])
    if game == 'des' and name == 'Fil_Dof':
        # Demon's Souls' depth of field mixes by the blurred image's alpha times a fixed 2: that 2 goes to 0
        for off, v in sorted(constants(u).items()):
            if v[0] == 2.0 and off not in slots:
                out.append((off, DOF, 'SET', 0x1, (0, 0, 0, 0)))
    return out

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--ds', required=True)
    ap.add_argument('--des', required=True)
    args = ap.parse_args()
    rows = []
    for game, path, prefix in (('ds', args.ds, 'FRPG_'), ('des', args.des, 'DS_')):
        for fname, blob in bnd3(undcx(open(path, 'rb').read())):
            if not fname.endswith('.fpo'):
                continue
            name = fname[:-4]
            name = name[len(prefix):] if name.startswith(prefix) else name
            if name not in BY_SLOT:
                continue
            u, slots = program(blob)
            ov = overrides(game, name, u, slots)
            if ov:
                rows.append((game, name, shash(u), ov))
    w = sys.stdout.write
    w('/* Generated by tools/souls_shaders_table.py from the games\' Filter shader\n'
      ' * archives: the passes souls_shaders.c knows, and the constants each\n'
      ' * enhancement changes. Do not edit. C89. */\n\n')
    for i, (game, name, h, ov) in enumerate(rows):
        w('static const struct souls_override s_ov%d[] = /* %s %s */\n{\n' % (i, 'Dark Souls' if game == 'ds' else "Demon's Souls", name))
        for off, feat, op, mask, val in ov:
            w('   { 0x%04x, %s, SOULS_%s, 0x%x, { %s } },\n' % (off, feat, op, mask, ', '.join('%.1ff' % v for v in val)))
        w('};\n\n')
    w('static const struct souls_shader s_souls_shaders[] =\n{\n')
    for i, (game, name, h, ov) in enumerate(rows):
        w('   { 0x%08xu, 0x%08xu, "%s %s", s_ov%d, %d },\n' % (h >> 32, h & 0xffffffff, game, name, i, len(ov)))
    w('};\n')

main()
