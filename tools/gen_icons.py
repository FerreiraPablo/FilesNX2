"""Rasterize Lucide SVG icons (tools/lucide-src/*.svg, ISC license) into
smooth white-glyph PNGs at romfs/assets/icons/ (256x256).

Method: parse SVG path data, flatten beziers/arcs to polylines, stroke at
1024px supersample (round caps/joins, matching Lucide's 24-unit grid),
then LANCZOS-downscale to 256px for anti-aliased edges. RGB is forced to
white on every pixel so the renderer's tint/alpha interpolation can never
darken edges (transparent texels carry no colour). The app tints per theme.

Run: python tools/gen_icons.py
"""
import math
import os
import re
import xml.etree.ElementTree as ET

from PIL import Image, ImageDraw

SS = 1024          # supersample canvas px
OUT_PX = 256       # final icon px
K = SS / 24.0      # 24-unit box -> px

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "lucide-src")
OUT = os.path.join(HERE, "..", "romfs", "assets", "icons")
os.makedirs(OUT, exist_ok=True)


# ---------------- SVG path flattening ----------------

TOKEN_RE = re.compile(r"[MmLlHhVvCcSsQqTtAaZz]|[-+]?(?:\d*\.\d+|\d+\.?)(?:[eE][-+]?\d+)?")


def _cubic(p0, p1, p2, p3, segs=28):
    pts = []
    for i in range(1, segs + 1):
        t = i / segs
        u = 1.0 - t
        a, b, c, d = u * u * u, 3 * u * u * t, 3 * u * t * t, t * t * t
        pts.append((a * p0[0] + b * p1[0] + c * p2[0] + d * p3[0],
                    a * p0[1] + b * p1[1] + c * p2[1] + d * p3[1]))
    return pts


def _quad(p0, p1, p2, segs=22):
    pts = []
    for i in range(1, segs + 1):
        t = i / segs
        u = 1.0 - t
        pts.append((u * u * p0[0] + 2 * u * t * p1[0] + t * t * p2[0],
                    u * u * p0[1] + 2 * u * t * p1[1] + t * t * p2[1]))
    return pts


def _arc(p1, p2, rx, ry, phi_deg, large_arc, sweep):
    """Endpoint -> centre param (SVG spec F.6.5), flattened to polyline."""
    if rx == 0 or ry == 0 or p1 == p2:
        return [p2]
    phi = math.radians(phi_deg % 360.0)
    cosphi, sinphi = math.cos(phi), math.sin(phi)
    dx, dy = (p1[0] - p2[0]) / 2.0, (p1[1] - p2[1]) / 2.0
    x1p = cosphi * dx + sinphi * dy
    y1p = -sinphi * dx + cosphi * dy
    rx, ry = abs(rx), abs(ry)
    lam = x1p * x1p / (rx * rx) + y1p * y1p / (ry * ry)
    if lam > 1.0:
        s = math.sqrt(lam)
        rx *= s
        ry *= s
    num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p
    den = rx * rx * y1p * y1p + ry * ry * x1p * x1p
    coef = math.sqrt(max(0.0, num / den)) if den > 0 else 0.0
    if large_arc == sweep:
        coef = -coef
    cxp = coef * rx * y1p / ry
    cyp = coef * -ry * x1p / rx
    cx = cosphi * cxp - sinphi * cyp + (p1[0] + p2[0]) / 2.0
    cy = sinphi * cxp + cosphi * cyp + (p1[1] + p2[1]) / 2.0

    def angle(ux, uy, vx, vy):
        dot = ux * vx + uy * vy
        ln = math.hypot(ux, uy) * math.hypot(vx, vy)
        a = math.acos(max(-1.0, min(1.0, dot / ln))) if ln > 0 else 0.0
        return -a if (ux * vy - uy * vx) < 0 else a

    theta1 = angle(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry)
    dtheta = angle((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry)
    if not sweep and dtheta > 0:
        dtheta -= 2 * math.pi
    elif sweep and dtheta < 0:
        dtheta += 2 * math.pi
    segs = max(4, int(math.ceil(abs(dtheta) / (math.pi / 14.0))))
    pts = []
    for i in range(1, segs + 1):
        t = theta1 + dtheta * i / segs
        ct, st = math.cos(t), math.sin(t)
        pts.append((cx + rx * ct * cosphi - ry * st * sinphi,
                    cy + rx * ct * sinphi + ry * st * cosphi))
    pts[-1] = p2
    return pts


def flatten_path(d):
    """Return list of (points, closed) subpaths in 24-unit coordinates."""
    toks = TOKEN_RE.findall(d)
    i = 0
    n = len(toks)
    subpaths = []
    pts = None
    start = None
    cur = (0.0, 0.0)
    prev_c2 = None
    prev_q = None
    cmd = None

    def num():
        nonlocal i
        v = float(toks[i])
        i += 1
        return v

    def begin():
        nonlocal pts, start
        if pts is None:
            start = cur
            pts = [cur]

    while i < n:
        tok = toks[i]
        if tok.isalpha():
            cmd = tok
            i += 1
            if cmd in "Zz":
                if pts:
                    pts.append(start)
                    subpaths.append((pts, True))
                    pts = None
                cur = start
                prev_c2 = prev_q = None
                cmd = None
            continue
        if cmd is None:
            i += 1
            continue
        rel = cmd.islower()
        C = cmd.upper()
        base = cur if rel else (0.0, 0.0)

        if C == "M":
            x, y = num() + base[0], num() + base[1]
            if pts:
                subpaths.append((pts, False))
            cur = (x, y)
            start = cur
            pts = [cur]
            cmd = "l" if rel else "L"  # subsequent pairs are lineto
            prev_c2 = prev_q = None
        elif C == "L":
            begin()
            x, y = num() + base[0], num() + base[1]
            cur = (x, y)
            pts.append(cur)
            prev_c2 = prev_q = None
        elif C == "H":
            begin()
            cur = (num() + base[0], cur[1])
            pts.append(cur)
            prev_c2 = prev_q = None
        elif C == "V":
            begin()
            cur = (cur[0], num() + base[1])
            pts.append(cur)
            prev_c2 = prev_q = None
        elif C == "C":
            begin()
            p1 = (num() + base[0], num() + base[1])
            p2 = (num() + base[0], num() + base[1])
            p3 = (num() + base[0], num() + base[1])
            pts.extend(_cubic(cur, p1, p2, p3))
            prev_c2, prev_q = p2, None
            cur = p3
        elif C == "S":
            begin()
            if prev_c2 is not None:
                p1 = (2 * cur[0] - prev_c2[0], 2 * cur[1] - prev_c2[1])
            else:
                p1 = cur
            p2 = (num() + base[0], num() + base[1])
            p3 = (num() + base[0], num() + base[1])
            pts.extend(_cubic(cur, p1, p2, p3))
            prev_c2, prev_q = p2, None
            cur = p3
        elif C == "Q":
            begin()
            p1 = (num() + base[0], num() + base[1])
            p2 = (num() + base[0], num() + base[1])
            pts.extend(_quad(cur, p1, p2))
            prev_q, prev_c2 = p1, None
            cur = p2
        elif C == "T":
            begin()
            if prev_q is not None:
                p1 = (2 * cur[0] - prev_q[0], 2 * cur[1] - prev_q[1])
            else:
                p1 = cur
            p2 = (num() + base[0], num() + base[1])
            pts.extend(_quad(cur, p1, p2))
            prev_q, prev_c2 = p1, None
            cur = p2
        elif C == "A":
            begin()
            rx, ry, rot = num(), num(), num()
            large = int(num())
            sweep = int(num())
            p2 = (num() + base[0], num() + base[1])
            pts.extend(_arc(cur, p2, rx, ry, rot, large, sweep))
            prev_c2 = prev_q = None
            cur = p2
        else:
            i += 1
    if pts:
        subpaths.append((pts, False))
    return subpaths


# ---------------- rasterization ----------------

WHITE = (255, 255, 255, 255)


def scaled(pts):
    return [(x * K, y * K) for x, y in pts]


def stroke_subpaths(draw, subpaths, width_px):
    w = max(1, int(round(width_px)))
    r = w / 2.0
    for pts, closed in subpaths:
        if len(pts) < 2:
            if pts:
                x, y = pts[0][0] * K, pts[0][1] * K
                draw.ellipse([x - r, y - r, x + r, y + r], fill=WHITE)
            continue
        draw.line(scaled(pts), fill=WHITE, width=w, joint="curve")
        for (x, y) in (pts[0], pts[-1]):  # round caps
            px, py = x * K, y * K
            draw.ellipse([px - r, py - r, px + r, py + r], fill=WHITE)


def fill_subpaths(draw, subpaths):
    for pts, closed in subpaths:
        if len(pts) >= 3:
            draw.polygon(scaled(pts), fill=WHITE)


def parse_points(s):
    vals = [float(v) for v in re.findall(r"[-+]?(?:\d*\.\d+|\d+\.?)", s)]
    return [(vals[i], vals[i + 1]) for i in range(0, len(vals) - 1, 2)]


def render_svg(path, fill=False):
    tree = ET.parse(path)
    root = tree.getroot()
    stroke_w = float(root.get("stroke-width", "2"))
    img = Image.new("RGBA", (SS, SS), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)
    width_px = stroke_w * K

    def tag(el):
        return el.tag.split("}")[-1]

    for el in root.iter():
        t = tag(el)
        a = el.attrib
        if t == "path":
            d = a.get("d", "")
            if not d:
                continue
            subs = flatten_path(d)
            if fill:
                fill_subpaths(draw, subs)
            else:
                stroke_subpaths(draw, subs, width_px)
        elif t == "circle":
            cx, cy, r = float(a.get("cx", 0)), float(a.get("cy", 0)), float(a.get("r", 0))
            if fill:
                draw.ellipse([(cx - r) * K, (cy - r) * K, (cx + r) * K, (cy + r) * K], fill=WHITE)
            else:
                draw.ellipse([(cx - r) * K, (cy - r) * K, (cx + r) * K, (cy + r) * K],
                             outline=WHITE, width=max(1, int(round(width_px))))
        elif t == "rect":
            x, y = float(a.get("x", 0)), float(a.get("y", 0))
            w, h = float(a.get("width", 0)), float(a.get("height", 0))
            rx = float(a.get("rx", 0) or 0)
            box = [x * K, y * K, (x + w) * K, (y + h) * K]
            if fill:
                draw.rounded_rectangle(box, radius=rx * K, fill=WHITE)
            else:
                draw.rounded_rectangle(box, radius=rx * K, outline=WHITE,
                                       width=max(1, int(round(width_px))))
        elif t == "line":
            p = [(float(a.get("x1", 0)), float(a.get("y1", 0))),
                 (float(a.get("x2", 0)), float(a.get("y2", 0)))]
            stroke_subpaths(draw, [(p, False)], width_px)
        elif t == "polyline":
            stroke_subpaths(draw, [(parse_points(a.get("points", "")), False)], width_px)
        elif t == "polygon":
            p = parse_points(a.get("points", ""))
            if fill:
                fill_subpaths(draw, [(p + [p[0]], True)])
            else:
                stroke_subpaths(draw, [(p + [p[0]], True)], width_px)

    small = img.resize((OUT_PX, OUT_PX), Image.LANCZOS)
    # Force RGB white everywhere: alpha carries coverage, and any renderer
    # interpolation/tint then keeps the correct colour at edges.
    r_ch, g_ch, b_ch, a_ch = small.split()
    white = Image.new("L", small.size, 255)
    small = Image.merge("RGBA", (white, white, white, a_ch))
    return small


# app asset name -> (lucide source file, filled?)
ICONS = {
    "folder": ("folder", False), "folderplus": ("folder-plus", False),
    "file": ("file", False), "image": ("image", False),
    "music": ("music", False), "video": ("video", False),
    "archive": ("archive", False), "code": ("code", False),
    "app": ("app-window", False), "clock": ("clock", False),
    "star": ("star", True), "staro": ("star", False), "globe": ("globe", False),
    "trash": ("trash-2", False), "search": ("search", False),
    "grid": ("layout-grid", False), "list": ("list", False),
    "split": ("columns-2", False), "sidebar": ("panel-left", False),
    "plus": ("plus", False), "x": ("x", False), "check": ("check", False),
    "chevl": ("chevron-left", False), "chevr": ("chevron-right", False),
    "chevu": ("chevron-up", False), "chevd": ("chevron-down", False),
    "gear": ("settings", False), "back": ("arrow-left", False),
    "fwd": ("arrow-right", False), "up": ("arrow-up", False),
    "download": ("download", False), "upload": ("upload", False),
    "lock": ("lock", False), "eye": ("eye", False),
    "rotl": ("rotate-ccw", False), "rotr": ("rotate-cw", False),
    "crop": ("crop", False), "pin": ("map-pin", False),
    "home": ("house", False), "info": ("info", False),
    "play": ("play", True), "pause": ("pause", True),
    "skipback": ("skip-back", True), "skipfwd": ("skip-forward", True),
    "repeat": ("repeat", False), "shuffle": ("shuffle", False),
    "split1": ("square", False),
    "split3": ("columns-3", False),
}

if __name__ == "__main__":
    for name, (src, fill) in ICONS.items():
        img = render_svg(os.path.join(SRC, src + ".svg"), fill=fill)
        img.save(os.path.join(OUT, name + ".png"))
    # contact sheet (dark + light) for proofing, kept out of romfs
    names = list(ICONS.keys())
    cols, cell = 7, 150
    rows = (len(names) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * cell * 2 + 12, rows * cell + 10), (30, 30, 34))
    dr = ImageDraw.Draw(sheet)
    dr.rectangle([cols * cell + 6, 0, cols * cell * 2 + 12, rows * cell + 10], fill=(240, 240, 244))
    for i, name in enumerate(names):
        ic = Image.open(os.path.join(OUT, name + ".png")).resize((cell - 30, cell - 30), Image.LANCZOS)
        for side, bg in ((0, (24, 24, 28)), (1, (240, 240, 244))):
            x = side * (cols * cell + 6) + (i % cols) * cell + 15
            y = (i // cols) * cell + 15
            tinted = ic.copy()
            if side == 1:
                # recolour white glyph to near-black for the light panel
                a = tinted.split()[3]
                tinted = Image.merge("RGBA", (Image.new("L", tinted.size, 30),
                                               Image.new("L", tinted.size, 30),
                                               Image.new("L", tinted.size, 34), a))
            sheet.paste(tinted, (x, y), tinted)
        if side == 1:
            dr.text((x + 4, y + cell - 44), name, fill=(150, 150, 150))
    sheet.save(os.path.join(HERE, "_contact_sheet.png"))
    print(f"wrote {len(names)} icons to {OUT}")
