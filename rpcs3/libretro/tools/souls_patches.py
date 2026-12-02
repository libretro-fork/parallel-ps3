#!/usr/bin/env python3
"""Makes the renderer patches of Dark Souls and Demon's Souls in
rpcs3/libretro/libretro_patch.yml from the games' shader archives: the Filter
shaders each patch changes, known by the hash of their instructions
(rsx_fp_patch.c), and the constants each changes. Prints the patches of each
game; with --write, puts them in that game's block of the file in place of
the ones made before.

  souls_patches.py --ds <frpg_filter.shaderbnd.dcx> --des <ds_filter.shaderbnd> [--write libretro_patch.yml]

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
EYE, KEY = 'EYE', 'KEY'
BY_SLOT = {
    # Eye adaptation: adapted += (key / (scene + 0.001) - adapted) * (1 - 2^(-0.874 * P36.x)), the scene's
    # luminance clamped to P36.y..z: x is the step (time) of adaptation, w the key (the exposure aimed at)
    'Fil_CalcAdaptedLum': {0x36: [(EYE, 'SCALE', 0x1, (0, 0, 0, 0)), (KEY, 'SCALE', 0x8, (0, 0, 0, 0))]},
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
            o = BY_SLOT[name][slot]
            for one in (o if isinstance(o, list) else [o]):
                out.append((off,) + one)
    if game == 'des' and name == 'Fil_Dof':
        # Demon's Souls' depth of field mixes by the blurred image's alpha times a fixed 2: that 2 goes to 0
        for off, v in sorted(constants(u).items()):
            if v[0] == 2.0 and off not in slots:
                out.append((off, DOF, 'SET', 0x1, (0, 0, 0, 0)))
    return out

# The patches: name, notes, and per pass the features they take
PATCHES = [
    ('Disable Depth of Field', DOF, None,
     "The blur the game puts on near and distant scenery is gone: its depth-of-field pass mixes the sharp image "
     "back in whole."),
    ('Disable Camera Motion Blur', BLUR, None,
     "The blur the game adds while the camera turns is gone: its camera-blur pass gets a strength of 0."),
    ('Disable Vignette', VIGNETTE, None,
     "The darkening at the edges of the screen is gone: the tone-mapping pass gets a vignette strength of 0."),
    ('Disable Colour Grading', GRADE, None,
     "The colour tint each area puts on the image is skipped, leaving the colours as they were lit: the "
     "tone-mapping pass gets an identity colour matrix."),
    ('Bloom Strength', BLOOM, 'Strength',
     "How strongly bright light glows, against what the game sets: the tone-mapping pass's bloom weights are "
     "multiplied by it."),
    ('Eye Adaptation Speed', EYE, 'Speed',
     "How fast the exposure follows a change of light (walking out of a dark place into daylight), against the "
     "game's: the step the eye-adaptation pass takes each frame is multiplied by it. Slower makes changes of light "
     "gentler; with Unlock FPS the game takes the same step more often, so it adapts faster than at 30 FPS, which "
     "a slower setting evens out (25% at 120 FPS, 50% at 60, if the step is a frame's and not the time's)."),
    ('Exposure', KEY, 'Brightness',
     "How bright the picture is, against the exposure the game's eye adaptation aims at in each scene: the "
     "brightness it aims for is multiplied by it. Dark places get darker or brighter, bright places too."),
]

VALUES = {
    'Strength': ((0.0, 0.25, 0.5, 0.75, 1.5, 2.0), 0.5),
    'Speed': ((0.125, 0.25, 0.5, 0.75, 1.5, 2.0), 0.25),
    'Brightness': ((0.7, 0.8, 0.9, 1.1, 1.2, 1.35, 1.5), 1.2),
}

def entries(game, name, h, ov, feature, config):
    out = ['      - [ rsx_fp, 0x0, 0x%016x ] # %s' % (h, name)]
    for off, feat, op, mask, val in ov:
        if feat != feature:
            continue
        if op == 'SCALE':
            out.append('      - [ rsx_fmul, 0x%08x, "%s" ]' % ((mask << 16) | off, config))
            continue
        by = {}
        for k in range(4):
            if mask & (1 << k):
                by.setdefault(float(val[k]), 0)
                by[float(val[k])] |= 1 << k
        for v, m in sorted(by.items(), key=lambda x: x[1]):
            out.append('      - [ rsx_fset, 0x%08x, %s ]' % ((m << 16) | off, repr(v)))
    return out if len(out) > 1 else []

def patch(title, serials, name, notes, body, config=None):
    w = ['  "%s":' % name, '    Games:', '      "%s":' % title]
    for s in serials:
        w.append('        %s: [ %s ]' % s)
    w.append('    Author: "LibretroAdmin"')
    w.append('    Notes: >-')
    words, line = notes.split(), '     '
    for x in words:
        if len(line) + len(x) + 1 > 117:
            w.append(line)
            line = '     '
        line += ' ' + x
    w.append(line)
    if config:
        w += config
    w.append('    Patch Version: 1.0')
    w.append('    Patch:')
    return w + body

GAMES = {
    'ds': ('Dark Souls: Prepare to Die Edition', [('BLES01765', 'All')]),
    'des': ("Demon's Souls", [('BLUS30443', '01.00')]),
}
RENDERER = " Done by the renderer as it uploads the pass's settings: the game and its shaders are not changed."

def fxaa(h):
    """Dark Souls' FXAA (Fil_FxAA2): its search span clamp to 0 turns it off; its
    texel steps (1/1024, 1/720) over the resolution scale make it work at the
    rendering resolution"""
    off = ['      - [ rsx_fp, 0x0, 0x%016x ] # Fil_FxAA2' % h,
           '      - [ rsx_fset, 0x000102a0, 0.0 ] # the span\'s lower clamp, -8',
           '      - [ rsx_fset, 0x000102d0, 0.0 ] # its upper clamp, 8: no span, the pixel as it is']
    res = ['      - [ rsx_fp, 0x0, 0x%016x ] # Fil_FxAA2' % h,
           '      - [ rsx_fres, 0x00020060, 1.0 ] # 1/720',
           '      - [ rsx_fres, 0x000300c0, 1.0 ] # 1/1024, 1/720',
           '      - [ rsx_fres, 0x00010130, 1.0 ] # 1/1024',
           '      - [ rsx_fres, 0x000302f0, 1.0 ] # 1/1024, 1/720: the span\'s step']
    return off, res

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--ds', required=True)
    ap.add_argument('--des', required=True)
    ap.add_argument('--write')
    args = ap.parse_args()
    import io
    buf = io.StringIO()
    w = buf.write
    for game, path, prefix in (('des', args.des, 'DS_'), ('ds', args.ds, 'FRPG_')):
        rows, fx = [], None
        for fname, blob in bnd3(undcx(open(path, 'rb').read())):
            if not fname.endswith('.fpo'):
                continue
            name = fname[:-4]
            name = name[len(prefix):] if name.startswith(prefix) else name
            u, slots = program(blob)
            if name == 'Fil_FxAA2':
                fx = shash(u)
            if name not in BY_SLOT:
                continue
            ov = overrides(game, name, u, slots)
            if ov:
                rows.append((name, shash(u), ov))
        title, serials = GAMES[game]
        w('# ---- %s ----\n' % title)
        for pname, feature, config, notes in PATCHES:
            body = []
            for name, h, ov in rows:
                body += entries(game, name, h, ov, feature, config)
            if not body:
                continue  # the game has no such constant (Demon's Souls: no vignette)
            cfg = None
            if config:
                vals, default = VALUES[config]
                cfg = ['    Configurable Values:', '      "%s":' % config, '        Type: double_enum',
                       '        Value: %s' % repr(default), '        Allowed Values:']
                cfg += ['          "%s%%": %s' % (('%.1f' % (v * 100)).rstrip('0').rstrip('.'), repr(v)) for v in vals]
            w('\n'.join(patch(title, serials, pname, notes + RENDERER, body, cfg)) + '\n')
        taps = "Each of the four samples the game's shaders take" if game == 'ds' else "The one sample the game's shaders take"
        w('\n'.join(patch(title, serials, 'Softer Shadow Edges',
            "%s of the shadow map becomes 4 or 9, a texel of the map "
            "apart and each filtered by the hardware as the game's are, so shadow edges are smooth instead of "
            "stair-stepped. Changes the code of every shader of the game that samples the shadow map: those are made "
            "again when it is switched (a moment's stutter), and they cost the GPU more." % taps,
            ['      - [ rsx_fpcf, 0x0, "Samples" ] # every shadow map sample, over Samples by Samples'],
            ['    Configurable Values:', '      "Samples":', '        Type: long_enum', '        Value: 2',
             '        Allowed Values:', '          "4 (2x2)": 2', '          "9 (3x3)": 3'])) + '\n')
        if game == 'ds' and fx:
            off, res = fxaa(fx)
            w('\n'.join(patch(title, serials, 'Disable FXAA',
                "The game's anti-aliasing pass leaves the image as it is: its search for edges gets no room. "
                "For resolution scales where the image is sharp enough without it." + RENDERER, off,
                ['    Group: "FXAA"'])) + '\n')
            w('\n'.join(patch(title, serials, 'FXAA at Rendering Resolution',
                "The game's anti-aliasing pass steps by the pixels of the image as it is rendered, not by those of "
                "the game's own 1024x720: above 100% resolution scale it blurs the image less and finds edges "
                "where they are. Its steps follow the Resolution Scale core option." + RENDERER, res,
                ['    Group: "FXAA"'])) + '\n')
            w('\n'.join(patch(title, serials, 'Shadow Filter at Rendering Resolution',
                "Shadows are filtered with four samples of the shadow map one texel of the game's 2048 apart; "
                "the shadow map is rendered at the Resolution Scale too, so above 100% the samples are further "
                "apart than a texel and edges are softer and blockier. This puts them one texel of the scaled map "
                "apart: sharper shadow edges. In every shader of the game's that samples the shadow map (the "
                "samples' steps, plus or minus 1/2048, are not used for anything else)." + RENDERER,
                ['      - [ rsx_fmatch, 0x0, 0.00048828125 ] # 1/2048, in any program',
                 '      - [ rsx_fres, 0x000fffff, 1.0 ] # the components of a constant that are plus or minus it'])) + '\n')

    if not args.write:
        sys.stdout.write(buf.getvalue())
        return
    splice(args.write, buf.getvalue())

HASHES = {"Demon's Souls": 'PPU-83681f6110d33442329073b72b8dc88a2f677172',
          'Dark Souls: Prepare to Die Edition': 'PPU-d764d35ca136442f72228ab715a629f26994e641'}

def splice(path, text):
    """Each game's patches made here, removed from its executable's block and
    put at the block's end"""
    games = {}
    for part in text.split('# ---- ')[1:]:
        title, body = part.split(' ----\n', 1)
        games[HASHES[title]] = body.rstrip('\n').split('\n')
    made = set()
    for lines in games.values():
        made |= {l[3:-2] for l in lines if l.startswith('  "') and l.endswith('":')}
    old = open(path).read().split('\n')
    out, block, skip = [], None, False
    def close():
        if block in games:
            # before the blank and comment lines that end the block
            k = len(out)
            while k and (not out[k - 1] or out[k - 1].startswith('#')):
                k -= 1
            out[k:k] = games.pop(block)
    for l in old:
        if l and not l.startswith(' ') and not l.startswith('#'):
            close()
            block, skip = l.rstrip(':'), False
        elif l.startswith('  "') and l.endswith('":'):
            skip = block in games and l[3:-2] in made
        elif not l or not l.startswith(' '):
            skip = False  # a blank or comment line: the patches made here have none
        if not skip:
            out.append(l)
    close()
    assert not games, 'no block for %s' % list(games)
    open(path, 'w').write('\n'.join(out))

main()
