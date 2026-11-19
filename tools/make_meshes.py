#!/usr/bin/env python3
"""Builds Hearthbrew's own things for the lab: the fallbacks for anything the player's game doesn't have.

    python3 tools/make_meshes.py

Writes assets/meshes/Hearthbrew/*.nif and assets/textures/Hearthbrew/*.dds. The NIF layout (header, node,
shape, shader and texture-set blocks) is taken from tools/template.nif, a mesh Skyrim Yacht's make_meshes.py wrote
(itself made the same way, from a vanilla mesh's block layout only); every vertex, triangle and texel is ours.
Units are game units, z up, matching src/sim/Lab.h (layout).

The lab uses the game's own meshes wherever the player's game has one (src/plugin/Kit.cpp); the ingredients and
the potion are always their own.
"""
import io, math, os, struct, sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from nif import Nif

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..", "assets")
TEX = "textures\\Hearthbrew\\"
rng = np.random.default_rng(11)



# =================================================================== textures
def fbm(size, octaves=5, base=4, seed=None, aspect=(1, 1)):
    """Fractal value noise in 0..1, tiling."""
    g = np.random.default_rng(seed if seed is not None else rng.integers(1 << 30))
    h, w = size
    out = np.zeros((h, w))
    amp, tot = 1.0, 0.0
    for o in range(octaves):
        gh, gw = base * aspect[0] * (2 ** o), base * aspect[1] * (2 ** o)
        grid = g.random((gh, gw))
        img = Image.fromarray((grid * 255).astype(np.uint8), "L")
        # tile by wrapping: pad one cell then crop after resize
        big = np.pad(grid, ((0, 1), (0, 1)), mode="wrap")
        img = Image.fromarray((big * 65535).astype(np.uint16).astype(np.int32), "I")
        up = np.asarray(img.resize((w + w // gw, h + h // gh), Image.BICUBIC), dtype=np.float64)[:h, :w] / 65535.0
        out += up * amp
        tot += amp
        amp *= 0.5
    out /= tot
    return (out - out.min()) / (out.max() - out.min() + 1e-9)


def to_img(rgb):
    return Image.fromarray(np.clip(rgb, 0, 255).astype(np.uint8), "RGB")


def normal_from_height(hgt, strength, spec):
    dx = (np.roll(hgt, -1, 1) - np.roll(hgt, 1, 1)) * strength
    dy = (np.roll(hgt, -1, 0) - np.roll(hgt, 1, 0)) * strength
    n = np.stack([-dx, dy, np.ones_like(hgt)], -1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    rgb = (n * 0.5 + 0.5) * 255
    a = spec if isinstance(spec, np.ndarray) else np.full(hgt.shape, spec)
    return Image.fromarray(np.dstack([rgb, a]).clip(0, 255).astype(np.uint8), "RGBA")


def dds(path, img, fmt="DXT1"):
    """A block-compressed DDS (DXT1, or DXT5 with alpha) with mips down to 4 x 4 (as Skyrim Yacht writes them)."""
    img = img.convert("RGBA")
    levels = [img]
    while min(levels[-1].size) > 4:
        w, h = levels[-1].size
        levels.append(levels[-1].resize((w // 2, h // 2), Image.LANCZOS))
    body = b""
    for m in levels:
        buf = io.BytesIO()
        m.save(buf, format="DDS", pixel_format=fmt)
        body += buf.getvalue()[128:]
    w, h = img.size
    top = (w // 4) * (h // 4) * (8 if fmt == "DXT1" else 16)
    hdr = struct.pack("<4sIIIIIII11I", b"DDS ", 124, 0xA1007, h, w, top, 0, len(levels), *([0] * 11))
    hdr += struct.pack("<II4sIIIII", 32, 0x4, fmt.encode(), 0, 0, 0, 0, 0)
    hdr += struct.pack("<IIIII", 0x401008, 0, 0, 0, 0)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, "wb").write(hdr + body)


def save_tex(name, rgb, height, strength, spec):
    out = os.path.join(ROOT, "textures", "Hearthbrew")
    dds(os.path.join(out, name + ".dds"), to_img(rgb), "DXT1")
    dds(os.path.join(out, name + "_n.dds"), normal_from_height(height, strength, spec), "DXT5")
    print("texture", name)


def colorize(t, stops):
    """t in 0..1 -> colour along the stops [(t, (r, g, b)), ...]"""
    out = np.zeros(t.shape + (3,))
    for k in range(len(stops) - 1):
        t0, c0 = stops[k]
        t1, c1 = stops[k + 1]
        m = (t >= t0) & (t <= t1)
        f = ((t - t0) / (t1 - t0 + 1e-9))[m][:, None]
        out[m] = np.array(c0) * (1 - f) + np.array(c1) * f
    return out


def tex_wood(name, size, base, dark, plank, seed, spec=40):
    """Planks running along u: grain streaks, a seam between planks every 'plank' of v."""
    h, w = size
    n1 = fbm(size, 6, 4, seed, (1, 8)) if False else fbm(size, 6, 3, seed)
    v = np.linspace(0, 1, h, endpoint=False)[:, None] * np.ones((1, w))
    u = np.linspace(0, 1, w, endpoint=False)[None, :] * np.ones((h, 1))
    streak = fbm((h, w // 8), 4, 6, seed + 1)
    streak = np.asarray(Image.fromarray((streak * 255).astype(np.uint8)).resize((w, h), Image.BICUBIC), dtype=np.float64) / 255.0
    grain = 0.5 + 0.5 * np.sin((v * 90 + streak * 9.0 + n1 * 2.0) * math.pi)
    t = np.clip(0.55 * grain + 0.45 * n1, 0, 1)
    rgb = np.array(dark) * (1 - t[..., None]) + np.array(base) * t[..., None]
    height = 0.35 * grain + 0.4 * n1
    if plank:
        pv = (v * plank) % 1.0
        seam = np.exp(-((np.minimum(pv, 1 - pv)) / 0.012) ** 2)
        rgb *= (1 - 0.6 * seam)[..., None]
        height -= seam * 0.8
        # each plank a shade of its own
        idx = np.floor(v * plank).astype(int)
        shade = 0.88 + 0.24 * np.random.default_rng(seed).random(plank + 1)[idx]
        rgb *= shade[..., None]
    save_tex(name, rgb, height, 3.0, spec)


def tex_stone(name, size, cells, base, mortar, seed, spec=25):
    """Irregular blocks (Voronoi) with mortar between."""
    h, w = size
    g = np.random.default_rng(seed)
    pts = g.random((cells, 2)) * [w, h]
    yy, xx = np.mgrid[0:h, 0:w]
    best = np.full((h, w), 1e9)
    second = np.full((h, w), 1e9)
    owner = np.zeros((h, w), int)
    for k, (px, py) in enumerate(pts):
        for ox in (-w, 0, w):
            for oy in (-h, 0, h):
                d = np.hypot(xx - px - ox, yy - py - oy)
                closer = d < best
                second = np.where(closer, best, np.minimum(second, d))
                owner = np.where(closer, k, owner)
                best = np.where(closer, d, best)
    edge = second - best
    joint = np.clip(edge / (w / cells ** 0.5 * 0.08), 0, 1)
    n = fbm(size, 6, 4, seed + 3)
    shade = 0.8 + 0.35 * g.random(cells)[owner]
    rgb = np.array(base) * (shade * (0.75 + 0.5 * n))[..., None]
    rgb = rgb * joint[..., None] + np.array(mortar) * (1 - joint[..., None])
    height = joint * 0.8 + n * 0.4
    save_tex(name, rgb, height, 4.0, spec)


def tex_noise(name, size, stops, seed, strength=2.0, spec=30, octaves=6, base=4):
    n = fbm(size, octaves, base, seed)
    save_tex(name, colorize(n, stops), n, strength, spec)
    return n


# =================================================================== geometry
def nb(c):
    return max(0, min(255, int(round((c + 1.0) * 127.5))))


def vert(p, uv, n, t, bt):
    return (struct.pack("<4f", p[0], p[1], p[2], bt[0]) + struct.pack("<e", uv[0]) + struct.pack("<e", uv[1]) +
            bytes([nb(n[0]), nb(n[1]), nb(n[2]), nb(bt[1])]) + bytes([nb(t[0]), nb(t[1]), nb(t[2]), nb(bt[2])]))


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def norm(v):
    l = math.sqrt(sum(c * c for c in v)) or 1.0
    return tuple(c / l for c in v)


def sub(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def add(a, b):
    return (a[0] + b[0], a[1] + b[1], a[2] + b[2])


def mul(a, s):
    return (a[0] * s, a[1] * s, a[2] * s)


class Mesh:
    def __init__(self):
        self.V, self.I = [], []

    def v(self, p, uv, n, t):
        n = norm(n)
        t = norm(sub(t, mul(n, dot(t, n)))) if abs(dot(norm(t), n)) < 0.999 else norm(cross(n, (0, 0, 1) if abs(n[2]) < 0.9 else (1, 0, 0)))
        self.V.append((p, uv, n, t, cross(n, t)))
        return len(self.V) - 1

    def tri(self, a, b, c):
        self.I += [a, b, c]

    def quad(self, ps, uvs, n=None, t=None):
        """Four corners counter-clockwise seen from the front."""
        if n is None:
            n = norm(cross(sub(ps[1], ps[0]), sub(ps[3], ps[0])))
        if t is None:
            t = norm(sub(ps[1], ps[0]))
        k = [self.v(p, uv, n, t) for p, uv in zip(ps, uvs)]
        self.I += [k[0], k[1], k[2], k[0], k[2], k[3]]

    def box(self, x0, x1, y0, y1, z0, z1, uscale=None, faces="xXyYzZ"):
        """An axis-aligned box; uvs in units / uscale (or 0..1 per face)."""
        def uv(a, b, la, lb):
            return (a / uscale, b / uscale) if uscale else ((a - la[0]) / (la[1] - la[0]), (b - lb[0]) / (lb[1] - lb[0]))
        X, Y, Z = (x0, x1), (y0, y1), (z0, z1)
        if "Z" in faces:
            self.quad([(x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)], [uv(x0, -y0, X, (-y1, -y0)), uv(x1, -y0, X, (-y1, -y0)), uv(x1, -y1, X, (-y1, -y0)), uv(x0, -y1, X, (-y1, -y0))])
        if "z" in faces:
            self.quad([(x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0)], [uv(x0, y1, X, Y), uv(x1, y1, X, Y), uv(x1, y0, X, Y), uv(x0, y0, X, Y)])
        if "y" in faces:
            self.quad([(x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)], [uv(x0, -z0, X, (-z1, -z0)), uv(x1, -z0, X, (-z1, -z0)), uv(x1, -z1, X, (-z1, -z0)), uv(x0, -z1, X, (-z1, -z0))])
        if "Y" in faces:
            self.quad([(x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1)], [uv(-x1, -z0, (-x1, -x0), (-z1, -z0)), uv(-x0, -z0, (-x1, -x0), (-z1, -z0)), uv(-x0, -z1, (-x1, -x0), (-z1, -z0)), uv(-x1, -z1, (-x1, -x0), (-z1, -z0))])
        if "x" in faces:
            self.quad([(x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1)], [uv(-y1, -z0, (-y1, -y0), (-z1, -z0)), uv(-y0, -z0, (-y1, -y0), (-z1, -z0)), uv(-y0, -z1, (-y1, -y0), (-z1, -z0)), uv(-y1, -z1, (-y1, -y0), (-z1, -z0))])
        if "X" in faces:
            self.quad([(x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)], [uv(y0, -z0, Y, (-z1, -z0)), uv(y1, -z0, Y, (-z1, -z0)), uv(y1, -z1, Y, (-z1, -z0)), uv(y0, -z1, Y, (-z1, -z0))])

    def rounded_box(self, sx, sy, sz, r, n=6, center=(0, 0, 0), noise=0.0, seed=0):
        """A box with rounded edges (the dice's method), each face mapped 0..1."""
        g = np.random.default_rng(seed)
        hs = (sx / 2, sy / 2, sz / 2)
        e = tuple(max(1e-4, h - r) for h in hs)
        faces = [((1, 0, 0), (0, 1, 0), (0, 0, 1)), ((-1, 0, 0), (0, -1, 0), (0, 0, 1)), ((0, 1, 0), (-1, 0, 0), (0, 0, 1)),
                 ((0, -1, 0), (1, 0, 0), (0, 0, 1)), ((0, 0, 1), (1, 0, 0), (0, 1, 0)), ((0, 0, -1), (1, 0, 0), (0, -1, 0))]
        wob = {}
        for nrm, a, b in faces:
            base = len(self.V)
            for i in range(n + 1):
                for j in range(n + 1):
                    s, t = i / n * 2 - 1, j / n * 2 - 1
                    p = tuple(nrm[k] * hs[k] + a[k] * s * hs[k] + b[k] * t * hs[k] for k in range(3))
                    c = tuple(max(-e[k], min(e[k], p[k])) for k in range(3))
                    d = sub(p, c)
                    dl = math.sqrt(dot(d, d))
                    dn = mul(d, 1 / dl) if dl > 1e-9 else nrm
                    q = add(c, mul(dn, r))
                    if noise:
                        key = tuple(round(x, 4) for x in q)
                        if key not in wob:
                            wob[key] = 1 + noise * (g.random() - 0.5)
                        q = mul(q, wob[key])
                    self.v(add(q, center), ((s * 0.5 + 0.5), 1 - (t * 0.5 + 0.5)), dn, a)
            for i in range(n):
                for j in range(n):
                    p0 = base + i * (n + 1) + j
                    p1 = base + (i + 1) * (n + 1) + j
                    p2 = base + (i + 1) * (n + 1) + j + 1
                    p3 = base + i * (n + 1) + j + 1
                    self.I += [p0, p1, p2, p0, p2, p3]

    def lathe(self, prof, segs=48, center=(0, 0, 0), urep=1.0, vrep=1.0, axis="z", a0=0.0, a1=2 * math.pi, skip=None):
        """Sweeps a profile [(r, h), ...] round an axis. The profile runs so the surface faces out on its left."""
        L = [0.0]
        for k in range(1, len(prof)):
            L.append(L[-1] + math.hypot(prof[k][0] - prof[k - 1][0], prof[k][1] - prof[k - 1][1]))
        tot = L[-1] or 1.0
        rows = []
        for i in range(segs + 1):
            ang = a0 + (a1 - a0) * i / segs
            ca, sa = math.cos(ang), math.sin(ang)
            row = []
            for k, (r, h) in enumerate(prof):
                k0, k1 = max(0, k - 1), min(len(prof) - 1, k + 1)
                dr, dh = prof[k1][0] - prof[k0][0], prof[k1][1] - prof[k0][1]
                nr, nh = dh, -dr  # the profile's normal (to the right of travel in (r, h))
                if axis == "z":
                    p = (center[0] + r * ca, center[1] + r * sa, center[2] + h)
                    nn = (nr * ca, nr * sa, nh)
                    tt = (-sa, ca, 0)
                else:  # along x
                    p = (center[0] + h, center[1] + r * ca, center[2] + r * sa)
                    nn = (nh, nr * ca, nr * sa)
                    tt = (0, -sa, ca)
                if abs(nr) + abs(nh) < 1e-9:
                    nn = (0, 0, 1) if axis == "z" else (1, 0, 0)
                row.append(self.v(p, (i / segs * urep, L[k] / tot * vrep), nn, tt))
            rows.append(row)
        for i in range(segs):
            for k in range(len(prof) - 1):
                if skip and skip(a0 + (a1 - a0) * (i + 0.5) / segs, (prof[k][1] + prof[k + 1][1]) * 0.5):
                    continue
                a, b, c, d = rows[i][k], rows[i + 1][k], rows[i + 1][k + 1], rows[i][k + 1]
                self.I += [a, c, b, a, d, c]

    def cylinder(self, p0, p1, r, segs=16, caps=True, cap_uv_scale=1.0, urep=1.0, wobble=0.0, seed=0):
        """A cylinder between two points; u along it, v round it."""
        g = np.random.default_rng(seed)
        d = sub(p1, p0)
        L = math.sqrt(dot(d, d))
        ax = mul(d, 1 / L)
        a = norm(cross(ax, (0, 0, 1) if abs(ax[2]) < 0.9 else (1, 0, 0)))
        b = cross(ax, a)
        rad = [r * (1 + wobble * (g.random() - 0.5)) for _ in range(segs)]
        rad.append(rad[0])
        base = len(self.V)
        for i in range(segs + 1):
            th = 2 * math.pi * i / segs
            dirv = add(mul(a, math.cos(th)), mul(b, math.sin(th)))
            for k, p in enumerate((p0, p1)):
                self.v(add(p, mul(dirv, rad[i])), (k * urep, i / segs), dirv, ax)
        for i in range(segs):
            # p0 ring i, p1 ring i, p1 ring i+1, p0 ring i+1: the quad as two triangles over one diagonal (p0_i - p1_i+1)
            # (it was two over crossing diagonals, which left holes toward the p0 end: thin rods showed as streaks)
            q0, q1, q2, q3 = base + 2 * i, base + 2 * i + 1, base + 2 * i + 3, base + 2 * i + 2
            self.I += [q0, q2, q1, q0, q3, q2]
        if caps:
            for k, (p, nn) in enumerate(((p0, mul(ax, -1)), (p1, ax))):
                c = self.v(p, (0.5, 0.5), nn, a)
                ring = []
                for i in range(segs + 1):
                    th = 2 * math.pi * i / segs
                    dirv = add(mul(a, math.cos(th)), mul(b, math.sin(th)))
                    ring.append(self.v(add(p, mul(dirv, rad[i])), (0.5 + 0.5 * math.cos(th) * cap_uv_scale, 0.5 + 0.5 * math.sin(th) * cap_uv_scale), nn, a))
                for i in range(segs):
                    if k == 0:
                        self.I += [c, ring[i + 1], ring[i]]
                    else:
                        self.I += [c, ring[i], ring[i + 1]]

    def ellipsoid(self, c, rx, ry, rz, segs=20, rings=12, noise=0.0, seed=0, flatten_bottom=None):
        g = np.random.default_rng(seed)
        base = len(self.V)
        wob = g.random((rings + 1, segs + 1)) if noise else None
        for i in range(rings + 1):
            ph = math.pi * i / rings - math.pi / 2
            for j in range(segs + 1):
                th = 2 * math.pi * j / segs
                n = (math.cos(ph) * math.cos(th), math.cos(ph) * math.sin(th), math.sin(ph))
                k = 1 + (noise * (wob[i][j % segs] - 0.5) if noise else 0)
                z = rz * n[2] * k
                if flatten_bottom is not None and z < -flatten_bottom:
                    z = -flatten_bottom
                p = (c[0] + rx * n[0] * k, c[1] + ry * n[1] * k, c[2] + z)
                self.v(p, (j / segs, i / rings), (n[0] / rx, n[1] / ry, n[2] / rz), (-math.sin(th), math.cos(th), 0))
        for i in range(rings):
            for j in range(segs):
                p0 = base + i * (segs + 1) + j
                p1 = p0 + 1
                p2 = p0 + segs + 2
                p3 = p0 + segs + 1
                self.I += [p0, p1, p2, p0, p2, p3]

    def bounds(self):
        ps = [v[0] for v in self.V]
        c = tuple((min(p[k] for p in ps) + max(p[k] for p in ps)) / 2 for k in range(3))
        r = max(math.sqrt(sum((p[k] - c[k]) ** 2 for k in range(3))) for p in ps)
        return c, r

    def data(self):
        return b"".join(vert(*v) for v in self.V), self.I


# =================================================================== NIF
def shader_block(template, texset_ref, spec, gloss):
    b = bytearray(template)
    struct.pack_into("<I", b, 0, 0)
    sf1, sf2 = struct.unpack_from("<II", b, 16)
    struct.pack_into("<II", b, 16, sf1 & ~0x80, sf2 & ~0x8000)
    struct.pack_into("<i", b, 40, texset_ref)
    struct.pack_into("<f", b, 72, float(gloss))
    struct.pack_into("<3f", b, 76, 1.0, 1.0, 1.0)
    struct.pack_into("<f", b, 88, float(spec))
    return bytes(b[:100])


def texset_block(paths):
    paths = list(paths) + [""] * (9 - len(paths))
    return struct.pack("<I", 9) + b"".join(struct.pack("<I", len(p)) + p.encode() for p in paths)


def write_nif(out, root_name, shapes):
    """shapes: [(name, Mesh, texture name, (spec, gloss))]"""
    n = Nif(open(os.path.join(HERE, "template.nif"), "rb").read())
    assert [n.type(i) for i in range(len(n.blocks))][:3] == ["BSFadeNode", "BSInvMarker", "BSXFlags"], "unexpected template"
    shape_t, shader_t = n.blocks[6], n.blocks[7]
    vd, = struct.unpack_from("<Q", shape_t, 100)
    assert (vd & 0xF) * 4 == 28, "the template's vertices must be 28 bytes (position, uv, normal, tangent)"
    n.shorts = [b"Hearthbrew\x00", b"\x00", b"make_meshes.py\x00"]
    n.strings = [root_name, "INV", "BSX"] + [s[0] for s in shapes]
    n.types = ["BSFadeNode", "BSInvMarker", "BSXFlags", "BSTriShape", "BSLightingShaderProperty", "BSShaderTextureSet"]
    blocks, tidx = [], []
    child_refs = [3 + 3 * i for i in range(len(shapes))]
    root = (struct.pack("<iI2i", 0, 2, 1, 2) + struct.pack("<iI", -1, 0x0E) + struct.pack("<3f", 0, 0, 0) +
            struct.pack("<9f", 1, 0, 0, 0, 1, 0, 0, 0, 1) + struct.pack("<f", 1.0) + struct.pack("<i", -1) +
            struct.pack("<I", len(shapes)) + b"".join(struct.pack("<i", r) for r in child_refs) + struct.pack("<I", 0))
    blocks += [root, struct.pack("<i3Hf", 1, 0, 0, 0, 1.0), struct.pack("<iI", 2, 0)]
    tidx += [0, 1, 2]
    for k, (name, mesh, tex, (spec, gloss)) in enumerate(shapes):
        me = 3 + 3 * k
        head = bytearray(shape_t[:108])
        struct.pack_into("<i", head, 0, 3 + k)
        struct.pack_into("<I", head, 12, 0x0E)
        struct.pack_into("<3f9ff", head, 16, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1.0)
        struct.pack_into("<i", head, 68, -1)
        c, r = mesh.bounds()
        struct.pack_into("<4f", head, 72, c[0], c[1], c[2], r)
        struct.pack_into("<iii", head, 88, -1, me + 1, -1)
        verts, idx = mesh.data()
        assert len(mesh.V) < 65536, f"{name}: too many vertices ({len(mesh.V)})"
        data = verts + struct.pack(f"<{len(idx)}H", *idx)
        shape = bytes(head) + struct.pack("<HHI", len(idx) // 3, len(mesh.V), len(data)) + data + struct.pack("<I", 0)
        path = tex if "\\" in tex else TEX + tex  # (a path with a folder is one of the game's own textures)
        blocks += [shape, shader_block(shader_t, me + 2, spec, gloss), texset_block([path + ".dds", path + "_n.dds"])]
        tidx += [3, 4, 5]
    n.blocks = [bytearray(b) for b in blocks]
    n.tidx = tidx
    n.groups = []
    n.footer = struct.pack("<II", 1, 0)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    open(out, "wb").write(n.write())
    print("wrote", os.path.relpath(out, ROOT), sum(len(s[1].V) for s in shapes), "vertices")


WOOD, STONE, IRON, MATTE = (0.3, 20), (0.15, 12), (1.0, 50), (0.1, 8)


def nif(name, shapes):
    write_nif(os.path.join(ROOT, "meshes", "Hearthbrew", name + ".nif"), "Hearthbrew" + name, shapes)



# =================================================================== the layout, read from src/sim/Lab.h
def read_layout():
    """The constants in Lab.h's layout namespace, worked out in order (they refer to each other)."""
    import re
    src = open(os.path.join(HERE, "..", "src", "sim", "Lab.h")).read()
    body = src[src.index("namespace layout"):]
    body = body[:body.index("\n\t}")]
    vals = {}
    for decl in re.findall(r"constexpr double ([^;]+);", body):
        for part in decl.split(","):
            name, expr = part.split("=")
            vals[name.strip()] = eval(expr.strip(), {}, dict(vals))
    return vals


L = read_layout()
# the candlestick's two candles: x, y, wick height, radius (as kCandleTops in Brew.cpp)
L_TOPS = [(-0.42, 0.05, L["kCandleH"] - 0.05, 0.5), (0.48, -0.1, L["kCandleH"] - 0.55, 0.45)]


# =================================================================== textures
def textures():
    tex_wood("wood", (512, 512), (176, 132, 88), (118, 82, 50), 0, 2, 45)
    tex_noise("stone", (512, 512), [(0, (96, 92, 86)), (0.5, (142, 136, 126)), (1, (186, 180, 168))], 3, 2.5, 30)
    # the mortar: a grey granite, dark and light grains speckled through it, a faint vein or two
    g = np.random.default_rng(31)
    base = fbm((1024, 1024), 6, 4, 32)
    rgb = colorize(base, [(0, (104, 102, 98)), (0.5, (138, 135, 129)), (1, (168, 164, 156))])
    dark = g.random((1024, 1024)) < 0.05
    light = g.random((1024, 1024)) < 0.04
    rgb[dark] *= 0.45
    rgb[light] = rgb[light] * 0.4 + np.array([226, 222, 214]) * 0.6
    blur = np.asarray(Image.fromarray(np.clip(rgb, 0, 255).astype(np.uint8)).resize((512, 512), Image.LANCZOS), dtype=np.float64)
    vein = np.abs(np.sin((fbm((512, 512), 4, 3, 33) * 3.0) * math.pi))
    blur *= (0.97 + 0.03 * np.clip(vein * 6, 0, 1))[..., None]
    save_tex("granite", blur, fbm((512, 512), 6, 8, 34) * 0.6 + base[::2, ::2] * 0.4, 2.5, 45)
    # the pestle: turned pale wood (the grain running along it)
    tex_wood("pestlewood", (512, 512), (186, 150, 104), (130, 96, 60), 0, 35, 35)
    tex_noise("iron", (512, 512), [(0, (38, 36, 34)), (0.6, (66, 63, 60)), (1, (92, 88, 84))], 4, 1.5, 120)
    tex_noise("brass", (512, 512), [(0, (118, 86, 34)), (0.5, (172, 132, 58)), (1, (214, 176, 96))], 5, 1.0, 200)
    # aged copper: dark and dull, with verdigris in the hollows
    n = fbm((512, 512), 6, 4, 6)
    pat = fbm((512, 512), 5, 8, 66)
    rgb = colorize(n, [(0, (70, 36, 22)), (0.5, (118, 64, 38)), (1, (150, 88, 54))])
    green = np.clip((pat - 0.62) / 0.2, 0, 1)[..., None]
    rgb = rgb * (1 - green * 0.75) + np.array([78, 116, 92]) * green * 0.75
    save_tex("copper", rgb, n * 0.6 + pat * 0.4, 1.4, 70)
    tex_noise("glass", (256, 256), [(0, (200, 214, 214)), (1, (232, 242, 240))], 7, 0.2, 255, 3)
    tex_noise("water", (256, 256), [(0, (180, 196, 200)), (1, (220, 232, 236))], 8, 0.6, 255, 4)
    tex_noise("powder", (256, 256), [(0, (170, 160, 140)), (1, (226, 218, 200))], 9, 3.0, 10, 6, 16)
    tex_noise("soot", (256, 256), [(0, (16, 14, 12)), (1, (52, 46, 40))], 10, 1.0, 10)
    tex_noise("leaf", (256, 256), [(0, (46, 74, 30)), (0.5, (78, 112, 46)), (1, (120, 148, 70))], 12, 2.0, 25, 5, 8)
    tex_noise("cork", (256, 256), [(0, (122, 88, 56)), (1, (184, 146, 104))], 11, 3.0, 10, 6, 16)
    brazier_textures()


def brazier_textures():
    # charcoal: near black, glinting, with grey ash flecks; leather for the bellows; pale wax for the candle and taper
    g = np.random.default_rng(71)
    n = fbm((256, 256), 6, 8, 72)
    rgb = colorize(n, [(0, (14, 13, 12)), (0.6, (34, 32, 30)), (1, (58, 55, 52))])
    ash = g.random((256, 256)) < 0.03
    rgb[ash] = rgb[ash] * 0.3 + np.array([150, 146, 140]) * 0.7
    save_tex("charcoal", rgb, n, 3.0, 60)
    tex_noise("leather", (256, 256), [(0, (58, 36, 22)), (0.5, (92, 60, 36)), (1, (124, 86, 54))], 73, 2.0, 30, 6, 8)
    # the distiller's round base: dark cut stone, rings and spokes cut in it (as the game's alchemy table's top)
    g = np.random.default_rng(76)
    n = fbm((512, 512), 6, 4, 77)
    rgb = colorize(n, [(0, (58, 54, 48)), (0.5, (88, 82, 72)), (1, (118, 110, 98))])
    yy, xx = np.mgrid[0:512, 0:512]
    rings = np.zeros((512, 512))
    for v in (0.06, 0.38, 0.72):
        rings = np.maximum(rings, np.exp(-((yy / 512 - v) / 0.006) ** 2))
    spokes = np.exp(-((((xx / 512) * 8) % 1 - 0.5) / 0.012) ** 2) * (yy / 512 > 0.38)
    groove = np.clip(rings + spokes, 0, 1)
    rgb = rgb * (1 - 0.55 * groove[..., None])
    pits = g.random((512, 512)) < 0.02
    rgb[pits] *= 0.6
    save_tex("slab", rgb, n * 0.7 - groove * 0.6, 3.0, 25)
    tex_noise("clay", (256, 256), [(0, (78, 46, 30)), (0.5, (112, 70, 44)), (1, (140, 92, 60))], 75, 1.8, 15, 6, 8)
    tex_noise("wax", (256, 256), [(0, (214, 200, 168)), (1, (238, 228, 204))], 74, 0.5, 60, 4, 4)


# =================================================================== the lab
STONE_S, WOOD_S, IRON_S, BRASS_S, GLASS_S, MATTE_S = (0.15, 12), (0.3, 20), (1.0, 50), (1.6, 80), (2.5, 200), (0.1, 8)


def circle_profile(cz, r, a0, a1, n):
    """Points (r, h) round a circle in the profile plane from angle a0 to a1 (0 is straight out, +90 up)."""
    out = []
    for i in range(n + 1):
        a = math.radians(a0 + (a1 - a0) * i / n)
        out.append((max(0.0, r * math.cos(a)), cz + r * math.sin(a)))
    return out


def lab():
    # the worktop (a table of the game's stands in for it when there is one)
    top = Mesh()
    top.box(-L["kTopW"] / 2, L["kTopW"] / 2, -L["kTopD"] / 2, L["kTopD"] / 2, -2.5, 0, uscale=40.0, faces="Zyxz")
    nif("Worktop", [("Worktop", top, "textures\\architecture\\farmhouse\\woodwalkway01", WOOD_S)])

    # the mortar: its base at the origin; the pestle: its grinding end at the origin, up along z
    # a granite mortar: a foot, a belly swelling out, a rolled lip, and a deep round bowl inside
    mortar = Mesh()
    R, r, fl, rim = L["kMortarR"], L["kMortarIn"], L["kMortarFloor"], L["kMortarRim"]
    prof = [(0.0, 0.0), (R * 0.72, 0.0), (R * 0.78, 0.18), (R * 0.74, 0.42), (R * 0.86, 0.62), (R * 0.97, rim * 0.42), (R, rim * 0.68),
            (R * 0.96, rim * 0.86), (R * 0.99, rim * 0.93), (R * 0.97, rim), (r + 0.25, rim + 0.02), (r + 0.05, rim - 0.15)]
    # the bowl inside: a smooth round hollow down to its floor
    for i in range(1, 13):
        a = math.radians(90.0 * i / 12)
        prof.append((r * math.cos(a) * 0.98 + 0.02, fl + (rim - 0.15 - fl) * (1.0 - math.sin(a))))
    prof[-1] = (0.0, fl)
    mortar.lathe(prof, 56, urep=3.0, vrep=1.5)
    nif("Mortar", [("Mortar", mortar, "granite", (0.35, 28))])
    # a stone pestle: a rounded grinding end, a waist, a long handle with a bead and a knob
    pestle = Mesh()
    pl = L["kPestleLen"]
    pestle.lathe([(0.0, 0.0), (0.45, 0.03), (0.78, 0.18), (0.95, 0.5), (0.98, 0.85), (0.82, 1.35), (0.55, pl * 0.3), (0.42, pl * 0.5),
                  (0.4, pl * 0.78), (0.5, pl * 0.84), (0.42, pl * 0.89), (0.46, pl * 0.95), (0.3, pl * 0.995), (0.0, pl)], 36, vrep=2.0)
    nif("Pestle", [("Pestle", pestle, "granite", (0.35, 28))])  # (the same stone as its mortar)

    # a heap of powder (the DLL scales it, and dresses it in its ingredient's own skin)
    # a mound of powder: a heap with a peak and a rough, granular face, unit radius and height (the DLL scales it and
    # dresses it in its ingredient's own skin)
    heap = Mesh()
    g = np.random.default_rng(21)
    rings, segs = 14, 40
    bump = g.random((rings + 1, segs)) * 0.12

    def h_at(r, j, i):
        return (1.0 - r) ** 1.35 * (1.0 + (bump[i][j % segs] - 0.06) * (0.4 + r)) if r < 1.0 else 0.0

    pts = []
    for i in range(rings + 1):
        r = i / rings
        row = []
        for j in range(segs + 1):
            a = 2 * math.pi * j / segs
            rr = r * (1.0 + (bump[i][j % segs] - 0.06) * 0.6 * r)
            row.append((rr * math.cos(a), rr * math.sin(a), h_at(r, j, i)))
        pts.append(row)
    idx = []
    for i in range(rings + 1):
        for j in range(segs + 1):
            p = pts[i][j]
            pr = pts[min(i + 1, rings)][j]
            pl = pts[max(i - 1, 0)][j]
            pa = pts[i][(j + 1) % segs]
            pb = pts[i][(j - 1) % segs]
            n = cross(sub(pr, pl), sub(pa, pb)) if i > 0 else (0, 0, 1)
            if dot(n, (0, 0, 1)) < 0:
                n = mul(n, -1)
            heap.v(p, (0.5 + p[0] * 0.5, 0.5 - p[1] * 0.5), n, (1, 0, 0))
    W = segs + 1
    for i in range(rings):
        for j in range(segs):
            a0, a1, b0, b1 = i * W + j, i * W + j + 1, (i + 1) * W + j, (i + 1) * W + j + 1
            heap.I += [a0, b0, b1, a0, b1, a1]
    nif("Powder", [("Powder", heap, "powder", MATTE_S)])

    # a dish for a ground powder, and the slop dish under the spout
    dr = L["kDishR"]
    dish = Mesh()
    dish.lathe([(0.0, 0.0), (dr * 0.55, 0.0), (dr * 0.92, 0.5), (dr, 1.25), (dr - 0.25, 1.25), (dr * 0.82, 0.6), (dr * 0.5, 0.25), (0.0, 0.22)], 36, urep=2.0)
    nif("Dish", [("Dish", dish, "wood", WOOD_S)])
    sr = L["kSlopR"]
    slop = Mesh()
    slop.lathe([(0.0, 0.0), (sr * 0.7, 0.0), (sr * 0.95, 0.8), (sr, 2.2), (sr - 0.3, 2.2), (sr * 0.88, 0.9), (sr * 0.6, 0.3), (0.0, 0.28)], 40, urep=2.0)
    nif("Slop", [("Slop", slop, "wood", WOOD_S)])

    # the candle: an iron candlestick (as the game's alchemy lab's) - a foot, a knotted stem, arms up to a tray - and on
    # the tray two fat candles in a pool of their melted wax draped over its edge. Its base at the origin; the candles'
    # wicks at kCandleTops (Lab.h)
    stick, wax, wick = Mesh(), Mesh(), Mesh()
    ch = L["kCandleH"]
    tray = ch - 1.75
    stick.lathe([(0.0, 0.0), (1.25, 0.0), (1.3, 0.18), (1.0, 0.3), (0.55, 0.42), (0.3, 0.6), (0.28, tray * 0.45), (0.42, tray * 0.5), (0.28, tray * 0.55),
                 (0.25, tray - 0.6), (0.0, tray - 0.6)], 24, urep=1.5)
    for k in range(4):
        a = math.radians(45 + 90 * k)
        stick.cylinder((0.2 * math.cos(a), 0.2 * math.sin(a), tray - 0.7), (1.15 * math.cos(a), 1.15 * math.sin(a), tray - 0.05), 0.07, 6)
    stick.lathe([(0.0, tray - 0.12), (1.3, tray - 0.12), (1.35, tray), (1.25, tray + 0.06), (0.0, tray + 0.02)], 32)
    # the wax pool, sagging over the tray's edge in drips
    g = np.random.default_rng(91)
    n = 36
    drip = [0.15 + 0.5 * g.random() ** 3 for _ in range(n)]
    for i in range(n):
        a0, a1 = 2 * math.pi * i / n, 2 * math.pi * (i + 1) / n
        for r0, r1, z0, z1, d0, d1 in ((0.0, 1.32, tray + 0.12, tray + 0.08, 0, 0), (1.32, 1.42, tray + 0.08, tray - 0.02, 0, 0), (1.42, 1.44, tray - 0.02, tray - 0.02, 1, 1)):
            za0 = z0 - (drip[i] if d0 else 0)
            za1 = z1 - (drip[i] if d1 else 0)
            zb1 = z1 - (drip[(i + 1) % n] if d1 else 0)
            zb0 = z0 - (drip[(i + 1) % n] if d0 else 0)
            p00 = (r0 * math.cos(a0), r0 * math.sin(a0), za0)
            p01 = (r1 * math.cos(a0), r1 * math.sin(a0), za1)
            p11 = (r1 * math.cos(a1), r1 * math.sin(a1), zb1)
            p10 = (r0 * math.cos(a1), r0 * math.sin(a1), zb0)
            wax.quad([p00, p01, p11, p10], [(0, 0), (1, 0), (1, 1), (0, 1)])
    # the candles: fat, their tops melted in a little, wax run down their sides
    for (cx, cy, top, r) in L_TOPS:
        wax.lathe([(0.0, tray + 0.1), (r, tray + 0.1), (r * 1.02, top - 0.25), (r * 0.9, top - 0.1), (r * 0.55, top - 0.18), (0.0, top - 0.2)], 24,
                  center=(cx, cy, 0), urep=1.0)
        for k in range(3):
            a = g.random() * 6.28
            ln = 0.3 + 0.5 * g.random()
            wax.ellipsoid((cx + r * math.cos(a), cy + r * math.sin(a), top - 0.2 - ln * 0.5), 0.12, 0.12, ln * 0.5, 8, 6)
        wick.cylinder((cx, cy, top - 0.25), (cx, cy, top + 0.05), 0.04, 6)
    nif("Burner", [("Stick", stick, "iron", IRON_S), ("Candles", wax, "wax", (0.4, 30)), ("Wick", wick, "soot", MATTE_S)])
    # the cutting board (Hearthcooking's: a rounded slab, its middle at the origin, in its board wood) and the knife
    # (lying along x, its handle at -x, the blade's edge down at z = 0, its spine up)
    board = Mesh()
    bw, bd, bh = L["kBoardW"], L["kBoardD"], L["kBoardH"]
    board.rounded_box(bw, bd, bh, 0.35, 8)
    nif("Board", [("Board", board, "board", WOOD_S)])
    knife, haft = Mesh(), Mesh()
    kl = L["kKnifeLen"]
    hl = kl * 0.38
    haft.box(-hl, 0.0, -0.13, 0.13, 0.15, 0.62, uscale=2.0)
    # the blade: a flat slab tapering to its point, its edge along the bottom
    n = 12
    pts = [(kl - hl) * i / n for i in range(n + 1)]
    for a, b in zip(pts, pts[1:]):
        ha, hb = 0.85 * (1 - (a / (kl - hl)) ** 2.2), 0.85 * (1 - (b / (kl - hl)) ** 2.2)
        for y in (-0.03, 0.03):
            knife.quad([(a, y, 0.0), (b, y, 0.0), (b, y, max(hb, 0.02)), (a, y, max(ha, 0.02))], [(a / kl, 1), (b / kl, 1), (b / kl, 0), (a / kl, 0)])
        knife.quad([(a, -0.03, ha), (b, -0.03, hb), (b, 0.03, hb), (a, 0.03, ha)], [(0, 0), (1, 0), (1, 1), (0, 1)])
    nif("Knife", [("Blade", knife, "iron", (1.6, 90)), ("Handle", haft, "pestlewood", WOOD_S)])

    # a cut piece's solid: a plain unit box drawn round it; the shader finds the piece inside it exactly (Hearthcooking's)
    hull = Mesh()
    hull.box(-0.5, 0.5, -0.5, 0.5, -0.5, 0.5, uscale=1.0)
    nif("Hull", [("Hull", hull, "powder", (0.4, 30))])

    # the round stone base the game's distiller stands on (so a vial fits under the retort's beak): made where it
    # stands, its top kPlinthH up, a rounded edge; and a wooden crate (a unit box, its bottom's middle at the origin) the
    # bellows sit on, their nozzle in the burner's grate
    ph, bx, by, br = L["kPlinthH"], L["kBaseX"], L["kBaseY"], L["kBaseR"]
    base = Mesh()
    fh = L["kBaseFoot"]  # (the game's table top sits on it)
    base.lathe([(0.0, 0.0), (br - 0.6, 0.0), (br - 0.4, 0.15), (br - 0.45, fh), (0.0, fh)], 96, center=(bx, by, 0), urep=1.0, vrep=1.0)
    nif("Plinth", [("Base", base, "slab", (0.4, 30))])
    crate = Mesh()
    crate.box(-0.5, 0.5, -0.5, 0.5, 0.0, 1.0, uscale=None)
    nif("Crate", [("Crate", crate, "board", WOOD_S)])
    # the bellows' stand: a wrought-iron cradle (two rails and two cross bars) on four splayed legs with round feet, a
    # stretcher round them low down; its top's middle over the origin, kBellowsZ - kPlinthH up (the bellows' bottom),
    # long along x (the bellows)
    sh = L["kBellowsZ"] - ph
    stand = Mesh()
    rx, ry, bt = 1.85, 0.85, 0.11
    for y in (-ry, ry):
        stand.box(-rx - 0.25, rx + 0.25, y - 0.06, y + 0.06, sh - bt, sh, uscale=2.0)  # the rails
    for x in (-rx, rx):
        stand.box(x - 0.06, x + 0.06, -ry - 0.06, ry + 0.06, sh - bt - 0.004, sh - 0.004, uscale=2.0)  # the cross bars
    feet = {}
    for sx in (-1, 1):
        for sy in (-1, 1):
            top = (sx * rx, sy * ry, sh - bt * 0.5)
            foot = (sx * (rx + 0.35), sy * (ry + 0.35), 0.1)
            feet[(sx, sy)] = foot
            stand.cylinder(top, foot, 0.075, 10)
            stand.cylinder((foot[0], foot[1], 0.0), (foot[0], foot[1], 0.1), 0.17, 12)
            # a curl at the top of each leg, over the rail's end
            stand.cylinder((sx * (rx + 0.25), sy * ry, sh - bt * 0.5), (sx * (rx + 0.25), sy * ry, sh + 0.16), 0.07, 8)
    zs = sh * 0.3
    def leg_at(sx, sy, z):
        t = (z - 0.1) / (sh - bt * 0.5 - 0.1)
        f = feet[(sx, sy)]
        return (f[0] + (sx * rx - f[0]) * t, f[1] + (sy * ry - f[1]) * t, z)
    for a, b in (((-1, -1), (1, -1)), ((-1, 1), (1, 1)), ((-1, -1), (-1, 1)), ((1, -1), (1, 1))):
        stand.cylinder(leg_at(*a, zs), leg_at(*b, zs), 0.05, 8)
    nif("BellowsStand", [("Stand", stand, "iron", IRON_S)])

    # the coals' grate, on top of the burner: an iron ring and a grid of thin bars (small square holes the air comes
    # up through), kGrateT thick, its bottom's middle at the origin; and a dark disk under it, glowing as the coals burn
    gr, gt, pitch, bw = 1.2, 0.08, 0.2, 0.065
    grate = Mesh()
    grate.lathe([(gr - 0.13, 0.0), (gr, 0.0), (gr, gt + 0.03), (gr - 0.13, gt + 0.03), (gr - 0.13, 0.0)], 48, urep=2.0)
    n = int(gr / pitch)
    for k in range(-n, n + 1):
        c = k * pitch
        if abs(c) >= gr - 0.1:
            continue
        hl = math.sqrt((gr - 0.08) ** 2 - c * c)
        grate.box(c - bw / 2, c + bw / 2, -hl, hl, 0.0, gt, uscale=2.0)
        grate.box(-hl, hl, c - bw / 2, c + bw / 2, 0.003, gt - 0.003, uscale=2.0)
    nif("CoalGrate", [("Grate", grate, "iron", IRON_S)])
    glow = Mesh()
    glow.lathe([(0.0, 0.0), (gr - 0.05, 0.0)], 32)
    nif("GrateGlow", [("Glow", glow, "soot", MATTE_S)])

    damper = Mesh()
    damper.box(-0.7, 0.7, -0.08, 0.0, -0.3, 0.3, uscale=1.0)
    damper.cylinder((0, 0, 0), (0, -0.35, 0), 0.16, 10)
    nif("Damper", [("Slide", damper, "brass", BRASS_S)])

    glassware()

    # the taper: a long thin spill of waxed straw, lying along x, its end to light at x = 5
    taper = Mesh()
    taper.cylinder((0, 0, 0), (5.0, 0, 0), 0.1, 8, urep=4.0)
    nif("Taper", [("Taper", taper, "wax", (0.3, 30))])

    # the brazier: an iron pan of coals (its bottom's middle at the origin) on an arm back to the notched post it rides
    # up and down (the post at +y, kPostY - kBurnerY away), and a handle at the front to wind it by
    pan = Mesh()
    pr = L["kPanR"]
    pan.lathe([(0.0, 0.0), (pr * 0.75, 0.0), (pr * 0.95, 0.45), (pr, 1.0), (pr - 0.14, 1.0), (pr * 0.82, 0.45), (pr * 0.62, 0.14), (0.0, 0.14)], 40, urep=2.0)
    py = L["kPostY"] - L["kBurnerY"]
    pan.box(-0.18, 0.18, pr - 0.1, py - 0.42, 0.55, 0.85, uscale=2.0)  # the arm
    for x0, x1, y0, y1 in ((-0.42, -0.26, py - 0.42, py + 0.42), (0.26, 0.42, py - 0.42, py + 0.42),
                           (-0.42, 0.42, py - 0.42, py - 0.26), (-0.42, 0.42, py + 0.26, py + 0.42)):
        pan.box(x0, x1, y0, y1, 0.35, 1.05, uscale=2.0)  # the sleeve round the post
    pan.box(-0.12, 0.12, py - 0.42, py - 0.2, 0.62, 0.78, uscale=2.0)  # its pawl in the notch
    # the handle, at the front on the left (between the stand's legs: at kHandleDeg round from +x)
    ha = math.radians(L["kHandleDeg"])
    d, pp = (math.cos(ha), math.sin(ha)), (-math.sin(ha), math.cos(ha))
    def at(r, side, z):
        return (d[0] * r + pp[0] * side, d[1] * r + pp[1] * side, z)
    pan.cylinder(at(pr - 0.05, -0.6, 0.85), at(pr + 1.1, -0.6, 0.95), 0.1, 8)
    pan.cylinder(at(pr - 0.05, 0.6, 0.85), at(pr + 1.1, 0.6, 0.95), 0.1, 8)
    pan.cylinder(at(pr + 1.1, -0.7, 0.95), at(pr + 1.1, 0.7, 0.95), 0.14, 10)
    nif("Brazier", [("Pan", pan, "iron", IRON_S)])
    post = Mesh()
    top = L["kPanHigh"] + 1.6
    post.box(-1.1, 1.1, -1.1, 1.1, 0.0, 0.3, uscale=2.0)
    post.box(-0.2, 0.2, -0.2, 0.2, 0.3, top, uscale=2.0)
    post.box(-0.32, 0.32, -0.32, 0.32, top, top + 0.25, uscale=2.0)
    for k in range(8):  # the notches the pawl drops into (one per Brazier::kNotches)
        z = L["kPanLow"] + 0.7 + (L["kPanHigh"] - L["kPanLow"]) * k / 7
        post.box(-0.2, 0.2, -0.32, -0.2, z - 0.06, z + 0.04, uscale=2.0)
    nif("BrazierPost", [("Post", post, "iron", IRON_S)])
    # a lump of charcoal (its bottom's middle at the origin), when the game has no charcoal of its own
    lump = Mesh()
    lump.ellipsoid((0, 0, 0.3), 0.55, 0.42, 0.32, 12, 8, noise=0.35, seed=81, flatten_bottom=0.28)
    nif("Coal", [("Coal", lump, "charcoal", (0.6, 40))])

    # the bellows, in three parts, pointing along +x (its nozzle's end at the origin): the lower board and the nozzle,
    # the upper board (its origin at the hinge, rotated open by the DLL) and the leather between (stretched up)
    def board(m, x0, x1, z0, z1, wb, wf):
        """A board tapering from wb (half-width, back at x0) to wf (front at x1): a slab, top and bottom and sides."""
        n = 10
        pts = [(x0 + (x1 - x0) * i / n, wb + (wf - wb) * (i / n) ** 0.8) for i in range(n + 1)]
        outline = [(x, -w) for x, w in pts] + [(x, w) for x, w in reversed(pts)]
        for z, up in ((z1, True), (z0, False)):
            cx = (x0 + x1) / 2
            c = m.v((cx, 0, z), (0.5, 0.5), (0, 0, 1 if up else -1), (1, 0, 0))
            ring = [m.v((x, y, z), ((x - x0) / (x1 - x0), 0.5 + y / (2 * wb)), (0, 0, 1 if up else -1), (1, 0, 0)) for x, y in outline]
            for i in range(len(ring)):
                a, b = ring[i], ring[(i + 1) % len(ring)]
                m.I += [c, b, a] if up else [c, a, b]
        for i in range(len(outline)):
            (xa, ya), (xb, yb) = outline[i], outline[(i + 1) % len(outline)]
            m.quad([(xa, ya, z0), (xa, ya, z1), (xb, yb, z1), (xb, yb, z0)], [(0, 0), (0, 1), (1, 1), (1, 0)])

    hx = -1.0  # the hinge
    low = Mesh()
    board(low, -6.0, hx, 0.0, 0.18, 1.3, 0.5)
    low.box(-7.3, -6.0, -0.17, 0.17, 0.02, 0.16, uscale=2.0)  # its handle
    nozzle = Mesh()
    nozzle.cylinder((hx - 0.3, 0, 0.3), (0, 0, 0.3), 0.2, 12)
    nif("BellowsBase", [("Board", low, "pestlewood", WOOD_S), ("Nozzle", nozzle, "brass", BRASS_S)])
    up = Mesh()
    board(up, -6.0 - hx, 0.0, 0.0, 0.18, 1.3, 0.5)
    up.box(-7.3 - hx, -6.0 - hx, -0.17, 0.17, 0.02, 0.16, uscale=2.0)
    nif("BellowsTop", [("Board", up, "pestlewood", WOOD_S)])
    # the leather: a wall round the boards' edge, nothing at the hinge, unit high at the back (x = -5 from the hinge)
    lea = Mesh()
    n = 10
    pts = [(-5.0 + 5.0 * i / n, 1.2 + (0.4 - 1.2) * (i / n) ** 0.8) for i in range(n + 1)]
    outline = [(x, -w) for x, w in pts] + [(x, w) for x, w in reversed(pts)]
    for i in range(len(outline)):
        (xa, ya), (xb, yb) = outline[i], outline[(i + 1) % len(outline)]
        ha, hb = -xa / 5.0, -xb / 5.0
        # pleated: tucked in a little halfway up
        m0 = lea
        mid = 0.82
        m0.quad([(xa, ya, 0), (xb, yb, 0), (xb, yb * mid, hb * 0.5), (xa, ya * mid, ha * 0.5)], [(0, 0), (1, 0), (1, 0.5), (0, 0.5)])
        m0.quad([(xa, ya * mid, ha * 0.5), (xb, yb * mid, hb * 0.5), (xb, yb, hb), (xa, ya, ha)], [(0, 0.5), (1, 0.5), (1, 1), (0, 1)])
    nif("BellowsLeather", [("Leather", lea, "leather", (0.3, 20))])

    # the stand the flask sits on, over the flame (made where it stands)
    stand = Mesh()
    bx, by, fz0 = L["kBurnerX"], L["kBurnerY"], L["kFlaskZ"]
    ring_r = 2.4
    n = 16
    for i in range(n):
        a0, a1 = 2 * math.pi * i / n, 2 * math.pi * (i + 1) / n
        stand.cylinder((bx + ring_r * math.cos(a0), by + ring_r * math.sin(a0), fz0 - 0.2), (bx + ring_r * math.cos(a1), by + ring_r * math.sin(a1), fz0 - 0.2), 0.2, 6, caps=False)
    for k in range(3):
        a = 2 * math.pi * k / 3 + 0.5
        stand.cylinder((bx + ring_r * math.cos(a), by + ring_r * math.sin(a), fz0 - 0.2), (bx + 4.6 * math.cos(a), by + 4.6 * math.sin(a), 0.0), 0.2, 6)
    nif("Stand", [("Stand", stand, "iron", IRON_S)])

    # the flask: a round bulb and a neck (made where it stands), glass; and the water's surface (a unit disk)
    flask = Mesh()
    br, nr = L["kBulbR"], L["kNeckR"]
    # a pear (as the game's alchemy lab's): round below its middle, then drawn in to a long neck
    prof = [(0.0, 0.0)] + circle_profile(br, br, -90, 0, 18)[1:]
    nh = L["kNeckTop"] - fz0
    for i in range(1, 13):
        t = i / 12
        r = br + (nr - br) * (1 - (1 - t) ** 2.2)
        prof.append((r, br + (nh - 0.3 - br) * t))
    prof += [(nr + 0.25, nh)]
    flask.lathe(prof, 40, center=(bx, by, fz0))
    nif("Flask", [("Glass", flask, "glass", GLASS_S)])
    water = Mesh()
    c = water.v((0, 0, 0), (0.5, 0.5), (0, 0, 1), (1, 0, 0))
    ring = [water.v((math.cos(2 * math.pi * i / 48), math.sin(2 * math.pi * i / 48), 0), (0.5 + 0.5 * math.cos(2 * math.pi * i / 48), 0.5 - 0.5 * math.sin(2 * math.pi * i / 48)), (0, 0, 1), (1, 0, 0)) for i in range(49)]
    for i in range(48):
        water.I += [c, ring[i], ring[i + 1]]
    nif("Liquid", [("Liquid", water, "water", (2.0, 120))])

    # the alembic: a copper head on the neck, its pipe running down to the spout (made where it stands)
    head, pipe = Mesh(), Mesh()
    nt, ht = L["kNeckTop"], L["kHeadTop"]
    # the still-head: a collar over the neck, a wide shoulder, an onion dome and a knob on top
    head.lathe([(nr + 0.3, nt - 0.7), (nr + 0.55, nt - 0.7), (nr + 0.55, nt - 0.1), (1.9, nt + 0.15), (2.45, nt + 0.6), (2.5, nt + 1.0),
                (2.2, nt + 1.5), (1.5, ht - 1.0), (0.75, ht - 0.45), (0.35, ht - 0.25), (0.35, ht - 0.05), (0.5, ht + 0.1), (0.3, ht + 0.4), (0.0, ht + 0.45)],
               36, center=(bx, by, 0))
    sx, sy, sz = L["kSpoutX"], L["kSpoutY"], L["kSpoutZ"]
    pts = [(bx + 1.9, by, ht - 1.4), (bx + 4.5, by, ht - 2.4), (sx - 1.5, sy, sz + 1.2), (sx, sy, sz + 0.1)]
    rings = Mesh()
    for a, b in zip(pts, pts[1:]):
        pipe.cylinder(a, b, 0.26, 12)
        # jointed, as the game's: a ring every so often along it
        d = math.dist(a, b)
        for k in range(1, int(d / 0.9)):
            t = k / int(d / 0.9)
            c = tuple(a[j] + (b[j] - a[j]) * t for j in range(3))
            dv = tuple((b[j] - a[j]) / d for j in range(3))
            rings.cylinder(tuple(c[j] - dv[j] * 0.1 for j in range(3)), tuple(c[j] + dv[j] * 0.1 for j in range(3)), 0.34, 12)
    pipe.cylinder((sx, sy, sz + 0.4), (sx, sy, sz - 0.3), 0.26, 12)  # the spout's lip, pointing down
    COPPER_S = (0.7, 35)
    nif("Alembic", [("Head", head, "copper", COPPER_S), ("Pipe", pipe, "soot", (0.6, 40)), ("Rings", rings, "brass", BRASS_S)])

    # the burner the brazier's coals sit in (as the game's alchemy lab's): a squat clay pot, an iron cage on it round
    # the coals' grate (which rides up and down inside it), gaps in the cage for the grate's arm and its handle
    pot = Mesh()
    bx2, by2 = L["kBurnerX"], L["kBurnerY"]
    ptop = L["kPanLow"] - 0.1
    pot.lathe([(0.0, 0.0), (3.0, 0.0), (3.05, 0.2), (2.75, ptop * 0.5), (2.45, ptop - 0.15), (2.55, ptop), (2.25, ptop), (2.2, ptop - 0.3), (0.0, ptop - 0.3)],
              40, center=(bx2, by2, 0), urep=2.0)
    cage = Mesh()
    ctop = L["kPanHigh"] + 1.1
    gaps = (90.0, L["kHandleDeg"])
    for k in range(14):
        ang = k * 360.0 / 14
        if any(min(abs(ang - g), 360 - abs(ang - g)) < 16 for g in gaps):
            continue
        a = math.radians(ang)
        cage.cylinder((bx2 + 2.35 * math.cos(a), by2 + 2.35 * math.sin(a), ptop), (bx2 + 2.3 * math.cos(a), by2 + 2.3 * math.sin(a), ctop), 0.09, 6)
    for z in (ptop + 0.05, ctop):
        n = 28
        for i in range(n):
            a0, a1 = 2 * math.pi * i / n, 2 * math.pi * (i + 1) / n
            cage.cylinder((bx2 + 2.35 * math.cos(a0), by2 + 2.35 * math.sin(a0), z), (bx2 + 2.35 * math.cos(a1), by2 + 2.35 * math.sin(a1), z), 0.1, 6, caps=False)
    nif("BurnerPot", [("Pot", pot, "clay", (0.2, 15)), ("Cage", cage, "iron", IRON_S)])

    # the vial: an egg-shaped glass body on a small flat foot, a short neck with a flared lip; an iron collar round its
    # neck (a band, a ring and a clasp in front: drawn apart from the glass, which is see-through); and its cork. Its
    # base at the origin, kVialH high.
    vh = L["kVialH"]
    s_ = vh / 4.6  # (made 4.6 high, scaled to the vial's height)

    def body_r(z):
        """The glass's outside radius at height z (unscaled): an egg, widest low down, drawn in to the neck."""
        if z <= 0.0:
            return 0.62
        if z < 3.5:
            t = z / 3.5
            return max(0.42, 0.62 + 0.72 * math.sin(math.pi * min(1.0, t * 1.12)) ** 0.85 - 0.25 * t)
        return 0.42

    prof = [(0.0, 0.0), (0.62, 0.0)]
    for i in range(1, 24):
        z = 3.5 * i / 24
        prof.append((body_r(z), z))
    prof += [(0.42, 3.5), (0.38, 3.7), (0.38, 4.4), (0.5, 4.5), (0.47, 4.6), (0.0, 4.6)]
    vial = Mesh()
    vial.lathe([(r * s_, z * s_) for r, z in prof], 36)
    nif("Vial", [("Glass", vial, "glass", GLASS_S)])  # (open: its cork lies by it till it's stoppered)
    collar = Mesh()
    collar.lathe([(0.0, 3.32 * s_), (0.52 * s_, 3.32 * s_), (0.56 * s_, 3.42 * s_), (0.66 * s_, 3.48 * s_), (0.66 * s_, 3.58 * s_), (0.5 * s_, 3.62 * s_),
                  (0.44 * s_, 3.75 * s_), (0.44 * s_, 4.05 * s_), (0.5 * s_, 4.1 * s_), (0.0, 4.1 * s_)], 32)
    collar.box(-0.1 * s_, 0.1 * s_, -0.72 * s_, -0.5 * s_, 3.5 * s_, 3.9 * s_)  # the clasp
    collar.box(-0.16 * s_, 0.16 * s_, -0.74 * s_, -0.66 * s_, 3.62 * s_, 3.78 * s_)
    nif("VialCollar", [("Collar", collar, "iron", IRON_S)])
    # what's in it: the inside of the body filled to a level, in steps (the DLL picks the nearest), each a closed solid
    for k in range(1, 17):
        h = 3.45 * k / 16
        lp = [(0.0, 0.08)]
        n = max(2, int(24 * h / 3.45))
        for i in range(n + 1):
            z = 0.08 + (h - 0.08) * i / n
            lp.append((max(0.05, body_r(z) - 0.09), z))
        lp.append((0.0, h))
        liq = Mesh()
        liq.lathe([(r * s_, z * s_) for r, z in lp], 28)
        nif(f"VialLiquid{k:02d}", [("Liquid", liq, "water", (2.0, 120))])
    cork = Mesh()
    cork.cylinder((0, 0, 4.25 * s_), (0, 0, 4.95 * s_), 0.41 * s_, 12)
    nif("Cork", [("Cork", cork, "cork", MATTE_S)])
    # the flask's stopper: a tapered cork plug for its wide mouth (its bottom's middle at the origin)
    stop = Mesh()
    stop.lathe([(0.0, 0.0), (0.74, 0.0), (0.8, 0.05), (0.96, 0.95), (0.92, 1.05), (0.0, 1.05)], 28, urep=2.0)
    nif("Stopper", [("Cork", stop, "cork", MATTE_S)])
    # a cork on its own (its base at the origin), lying on the bench by the vial till it's needed
    loose = Mesh()
    loose.cylinder((0, 0, -0.42 * s_), (0, 0, 0.42 * s_), 0.41 * s_, 14)
    nif("CorkLoose", [("Cork", loose, "cork", MATTE_S)])

    # (from Hearthcooking: its clove texture, assets/textures/Hearthbrew/clove.dds, is Hearthcooking's)
    # garlic broken into its cloves: a row of them along x, each a plump crescent lying on its side
    cloves = Mesh()

    def clove(m, at, yaw, roll, length, seed):
        """One clove: a plump crescent - a rounded back, a flatter inside face, a point at its tip, a flat root."""
        g = np.random.default_rng(seed)
        nt, na = 18, 20
        base = len(m.V)
        w = length * 0.66                      # its width at the widest: plump
        cy, sy = math.cos(yaw), math.sin(yaw)
        cr, sr = math.cos(roll), math.sin(roll)
        pts = []
        for i in range(nt + 1):
            t = i / nt
            # thick toward the root end (t 0), drawn to a point at the tip (t 1)
            prof = (math.sin(math.pi * (0.1 + 0.9 * t)) ** 0.6) * (1.0 - 0.35 * t ** 2.5)
            prof = max(prof, 0.0) if i < nt else 0.0
            bend = 0.16 * length * math.sin(math.pi * t) * (0.6 + 0.4 * t)   # the back curves up and over
            for j in range(na + 1):
                th = 2 * math.pi * j / na
                cy_, cz_ = math.cos(th), math.sin(th)
                # the back (z+) round and full, the inside (z-) flatter, the sides a little pinched (a wedge)
                rz = w * 0.5 * prof * (1.0 if cz_ > 0 else 0.55)
                ry = w * 0.5 * prof * (0.85 + 0.15 * abs(cz_))
                x = (t - 0.5) * length
                y = cy_ * ry
                z = cz_ * rz + bend
                pts.append((x, y, z, t, j / na, cy_, cz_))
        # placed: turned about z (yaw), then rolled about its length, standing in the mortar
        out = []
        for (x, y, z, t, v, ny, nz) in pts:
            y2, z2 = y * cr - z * sr, y * sr + z * cr
            ny2, nz2 = ny * cr - nz * sr, ny * sr + nz * cr
            X, Y = x * cy - y2 * sy, x * sy + y2 * cy
            nX, nY = -ny2 * sy, ny2 * cy
            out.append(((X + at[0], Y + at[1], z2 + at[2]), (t, v), (nX, nY, nz2), (cy, sy, 0)))
        zmin = min(p[0][2] for p in out) - at[2]  # (in the mortar, or up on the others)
        for (pp, uv, n, tg) in out:
            m.v((pp[0], pp[1], pp[2] - zmin), uv, n, tg)
        for i in range(nt):
            for j in range(na):
                p0 = base + i * (na + 1) + j
                m.I += [p0, p0 + na + 1, p0 + 1, p0 + 1, p0 + na + 1, p0 + na + 2]
        # the root end closed flat
        c = m.v(((-0.5 * length) * cy + at[0], (-0.5 * length) * sy + at[1], out[0][0][2] - zmin), (0, 0.5), (-cy, -sy, 0), (0, 0, 1))
        for j in range(na):
            m.I += [c, base + j + 1, base + j]

    # a loose handful, longest along x (about 5 long: half that in the mortar), each clove 15% fuller than before
    lay = [(-1.55, -0.3, 0.3, 0.4, 0.0), (-0.5, 0.4, -0.6, -0.3, 0.0), (0.6, -0.35, 2.8, 0.5, 0.0), (1.6, 0.35, 2.4, -0.4, 0.0),
           (0.05, -0.05, 1.2, 1.3, 0.55), (-1.0, 0.1, 3.5, -1.1, 0.45), (1.05, 0.05, -0.3, 0.9, 0.5)]
    for k, (x, y, yaw, roll, up) in enumerate(lay):
        clove(cloves, (x * 1.15, y * 1.15, up * 1.15), yaw, roll, 1.56 * 1.15, 70 + k)  # (15% bigger again)
    nif("GarlicCloves", [("Cloves", cloves, "clove", (0.45, 40))])

    # a sprig's worth of berries, for berries whose own mesh the lab can't draw: a loose cluster of little balls, the
    # DLL tints them the juice's colour (about 3 across, its base at the origin)
    berries = Mesh()
    g = np.random.default_rng(41)
    spots = [(0, 0, 0.42)] + [(0.78 * math.cos(a), 0.78 * math.sin(a), 0.36) for a in np.linspace(0, 2 * math.pi, 7, endpoint=False)] + \
            [(0.38 * math.cos(a), 0.38 * math.sin(a), 0.95) for a in np.linspace(0.4, 2 * math.pi + 0.4, 4, endpoint=False)]
    for k, (x, y, z) in enumerate(spots):
        r = 0.36 + 0.08 * g.random()
        berries.ellipsoid((x + 0.08 * g.random(), y + 0.08 * g.random(), z), r, r, r * 0.95, 14, 9, noise=0.03, seed=50 + k)
    nif("Berries", [("Berries", berries, "water", (1.4, 70))])

    # a sprig of a herb, for one whose own mesh the lab can't draw: a bent stem lying along x with leaves along it and a
    # flower head at its end (the DLL tints it the colour the herb grinds to); about 4.5 long, lying on the bench
    sprig = Mesh()
    g = np.random.default_rng(43)
    pts = [(-2.2 + 4.4 * t, 0.25 * math.sin(t * 3.0), 0.25 + 0.15 * math.sin(t * math.pi)) for t in np.linspace(0, 1, 7)]
    for a, b in zip(pts, pts[1:]):
        sprig.cylinder(a, b, 0.09, 8, caps=False)
    for k in range(9):
        t = 0.12 + 0.75 * k / 8
        x, y, z = -2.2 + 4.4 * t, 0.25 * math.sin(t * 3.0), 0.25 + 0.15 * math.sin(t * math.pi)
        side = 1 if k % 2 else -1
        ang = side * (0.7 + 0.3 * g.random())
        lx, ly = 0.55 * math.cos(ang) * 0.6, 0.55 * math.sin(ang)
        sprig.ellipsoid((x + lx * 0.6, y + ly, z + 0.04), 0.5, 0.2, 0.05, 12, 6)
    for k in range(6):  # its head: a tuft
        a = 2 * math.pi * k / 6
        sprig.ellipsoid((2.3 + 0.18 * math.cos(a), 0.25 * math.sin(3.0) + 0.18 * math.sin(a), 0.5), 0.22, 0.22, 0.3, 10, 6)
    nif("Sprig", [("Sprig", sprig, "leaf", (0.4, 25))])

    # an egg cracked into a dish: the yolk (a unit ball, squashed by the DLL) and the white (a thin lens, unit radius)
    yolk = Mesh()
    yolk.ellipsoid((0, 0, 0), 1.0, 1.0, 1.0, 28, 16)
    nif("Yolk", [("Yolk", yolk, "water", (2.0, 120))])
    white = Mesh()
    white.lathe([(0.0, -0.1), (0.9, -0.1), (1.0, 0.0), (0.9, 0.1), (0.5, 0.14), (0.0, 0.15)], 40)
    nif("White", [("White", white, "water", (2.0, 120))])


def glassware():
    """The distiller's glass, smooth and fine (the game's is coarse): made in the game's alchemy workbench mesh's own
    space, over its own glass (its sizes and places measured from it), to stand in its place. Teal: the flask on the
    burner and the bulb on its stand; green: the flask under the bulb and the retort with its beak."""
    def tube(m, a, b, ra, rb, segs=32, n=16):
        """A tapering glass tube from a to b (open ended)."""
        d = sub(b, a)
        ln = math.sqrt(dot(d, d))
        ax = mul(d, 1 / ln)
        u = norm(cross(ax, (0, 0, 1) if abs(ax[2]) < 0.9 else (1, 0, 0)))
        v = cross(ax, u)
        rows = []
        for k in range(n + 1):
            t = k / n
            c = add(a, mul(d, t))
            r = ra + (rb - ra) * t
            row = []
            for i in range(segs + 1):
                th = 2 * math.pi * i / segs
                dv = add(mul(u, math.cos(th)), mul(v, math.sin(th)))
                row.append(m.v(add(c, mul(dv, r)), (i / segs, t), dv, ax))
            rows.append(row)
        for k in range(n):
            for i in range(segs):
                p0, p1, p2, p3 = rows[k][i], rows[k][i + 1], rows[k + 1][i + 1], rows[k + 1][i]
                m.I += [p0, p1, p2, p0, p2, p3]

    def ball(cz, r, bottom=None, top=None, n=44):
        a0 = -90.0 if bottom is None else -math.degrees(math.acos(min(1.0, bottom / r)))
        a1 = 90.0 if top is None else math.degrees(math.acos(min(1.0, top / r)))
        return circle_profile(cz, r, a0, a1, n)

    def squat(rx, rz_lo, rz_hi, top=None, n=48):
        """A round flask a little squat, as the game's (its bottom flatter, to sit in its stand's ring): (r, h)
        from the bottom round to the top, or to the mouth's radius."""
        out = []
        for i in range(n + 1):
            a = -math.pi / 2 + math.pi * i / n
            r, h = rx * math.cos(a), (rz_lo if a < 0 else rz_hi) * math.sin(a)
            if top is not None and a > 0 and r < top:
                out.append((top, rz_hi * math.sqrt(max(0.0, 1 - (top / rx) ** 2))))
                break
            out.append((max(0.0, r), h))
        return out

    teal, green = Mesh(), Mesh()
    # the flask on the burner: round and a little squat, as the game's (its bottom in the stand's ring), an open mouth
    # on a short neck on top (poured into, stoppered), its arm down to the bulb
    c1, rx1, rlo1, rhi1 = (7.8, 111.85, 107.3), 6.9, 5.0, 5.3
    prof = squat(rx1, rlo1, rhi1, top=2.2)  # (a wide mouth: room to pour the ingredients in, and for its stopper)
    prof += [(2.2, 114.6 - c1[2]), (2.55, 114.85 - c1[2]), (2.6, 115.0 - c1[2]), (2.25, 115.05 - c1[2])]
    teal.lathe(prof, 64, center=c1)
    tip = (20.5, 106.7, 98.6)
    d = norm(sub(tip, c1))
    hz = math.hypot(d[0], d[1])
    t_out = 1.0 / math.sqrt((hz / rx1) ** 2 + (d[2] / rlo1) ** 2)  # (where the arm leaves it)
    tube(teal, add(c1, mul(d, t_out * 0.85)), tip, 1.5, 0.6)
    # the bulb on its stand: a ball, its neck down into the flask under it
    c2, r2 = (24.96, 104.88, 96.28), 7.3
    prof = [(1.05, 79.1 - 96.28)] + ball(0.0, r2, bottom=1.05, n=48)
    teal.lathe(prof, 64, center=c2)
    # the flask under the bulb: a round-bellied flask, its neck up round the bulb's
    prof = [(0.0, 66.0), (5.6, 66.0), (6.6, 66.4), (8.0, 67.8), (8.9, 69.6), (9.1, 70.8), (8.8, 72.2), (7.9, 73.8), (6.2, 75.0), (4.3, 76.0),
            (3.0, 78.2), (2.55, 80.4), (2.3, 82.6), (2.55, 83.1), (2.25, 83.3)]
    green.lathe(prof, 64, center=(25.0, 105.0, 0.0))
    # the retort: a ball on its dish, a short neck on top (the hose's), and its long beak down to the spout
    c3, r3 = (39.36, 79.6, 76.61), 8.95
    prof = ball(0.0, r3, top=1.3, n=48)
    prof += [(1.3, prof[-1][1] + 1.0), (1.45, prof[-1][1] + 1.2)]
    green.lathe(prof, 64, center=c3)
    btip = (8.6, 66.9, 69.4)
    d = norm(sub(btip, c3))
    tube(green, add(c3, mul(d, r3 * 0.6)), btip, 4.4, 0.75, 40, 24)
    nif("GlassTeal", [("Glass", teal, "glass", GLASS_S)])
    # the water in the flask on the burner (only there: the bulb and the flask under it start dry), a ball just inside
    # its glass, cut off at the water's level by the DLL
    fw = Mesh()
    fw.lathe(squat(rx1 - 0.25, rlo1 - 0.25, rhi1 - 0.25, n=40), 48, center=c1)
    nif("FlaskWater", [("Water", fw, "water", (2.0, 120))])
    nif("GlassGreen", [("Glass", green, "glass", GLASS_S)])


if __name__ == "__main__":
    if "--meshes-only" not in sys.argv:
        textures()
    lab()
