"""bent_spec.py - Linez's BENT page: what goes on the orange line card (drawn by tools/bent_board.py, unmodified).

The board is the simulator's line card: the line transformer T1 (the "telephone line" every signal crosses), a second
line T2 that is not supposed to be connected, the 88 mH loading coil L1, the ringing generator, the dial relay, three
exchange relays and the line codec U1. The bends:
  CROSSTALK  a capacitor bridged from line 2 onto line 1   -> another conversation bleeds in (delayed, band-limited)
  WET CABLE  coffee in the cable entry                       -> crackle, fry and high-frequency loss, a sagging line
  RING       a lead from the ringing generator to the line   -> 20 / 25 Hz ringing bursts in the exchange's cadence
  DIAL       the dial relay wired across the line            -> pulse dialling that breaks the line (or DTMF on Digi)
  COIL       a pot that pushes the loading coil into saturation -> resonant bump at the top of the band, and grit
  CLATTER    the exchange relays' supply tapped onto the line -> ratchets, relay pairs or frame slips, battery buzz
  EXCHANGE   which exchange the line runs through: Step (step-by-step), Xbar (crossbar), Digi (digital)
  BEND       the toggle that switches all of it in (down = the stock unit, bit for bit)

Extends bent_board.py at import time (the master copy stays untouched): a "orange" solder mask and a "parrot"
mascot (a parrot on a telephone wire). Both could later be folded into the master bent_board.py.
"""

import math

from PIL import Image, ImageDraw, ImageFilter

import bent_board as bb
from bent_board import P, PW, pts

# ---- the orange solder mask (Expiriment Lines' own colour, 2026-12-05; mustard is Loopsy's) -------------------
bb.MASKS["orange"] = dict(sub=(48, 20, 4), pour=(140, 62, 12), hi=(162, 76, 18), hi2=(196, 104, 36),
                         hatch=(186, 94, 30), panel=(26, 12, 4), line=(246, 226, 206),
                         dim=(236, 204, 176), edge=(34, 14, 2), bevel=(158, 76, 22))

# ---- the parrot mascot ---------------------------------------------------------------------------------------------
_original_mascot = bb.mascot_mask


def _parrot(x, y, s):
    """A parrot perched on a telephone wire, side-on, facing left (same conventions as bent_board.mascot_mask)."""
    m = Image.new("L", (bb.W * bb.K, bb.H * bb.K), 0)
    d = ImageDraw.Draw(m)
    extras, dots = [], []

    def T(px, py):
        return (x + px * s, y + py * s)

    def ell(cx, cy, rx, ry, fill=255):
        ax, ay = T(cx, cy)
        bb._ell(d, ax, ay, rx * s, ry * s, fill)

    def poly(points, fill=255):
        d.polygon(pts([T(*q) for q in points]), fill=fill)

    def tilted(cx, cy, rx, ry, ang, fill=255, n=48):
        a = math.radians(ang)
        ring = []
        for k in range(n):
            t = 2 * math.pi * k / n
            ex, ey = math.cos(t) * rx, math.sin(t) * ry
            ring.append((cx + ex * math.cos(a) - ey * math.sin(a), cy + ex * math.sin(a) + ey * math.cos(a)))
        poly(ring, fill)

    def cut(points, w):
        d.line(pts([T(*q) for q in points]), fill=0, width=PW(w * s), joint="curve")

    tilted(104, 118, 42, 66, -22)                                                   # body, leaning forward
    ell(70, 48, 33, 31)                                                             # head
    poly([(66, 70), (96, 66), (112, 92), (78, 100)])                                # neck
    poly([(112, 160), (136, 150), (196, 286), (186, 296), (160, 262), (150, 300), (140, 298), (124, 214)])   # tail
    # hooked beak: upper mandible over a small lower one, split from the head by a cut
    poly([(44, 34), (30, 36), (18, 48), (14, 64), (18, 80), (24, 70), (30, 60), (42, 56)])
    poly([(42, 60), (30, 66), (30, 76), (42, 74)])
    cut([(46, 32), (40, 46), (44, 60)], 3.2)
    cut([(20, 64), (36, 66)], 2.6)
    ell(66, 42, 10, 10, 0)                                                          # eye ring
    ell(64, 41, 4.6, 4.6)                                                           # pupil
    # the wing: an outline cut into the body, with three primaries at the tip
    cut(bb.bezier((82, 84), (132, 72), (152, 126), (138, 186), 30), 3.0)
    for k in range(3):
        cut([(112 + k * 9, 150 + k * 6), (132 + k * 3, 176 + k * 6)], 2.4)
    cut(bb.bezier((80, 96), (96, 104), (112, 104), (126, 98), 16), 2.2)            # neck ruff
    # feet gripping the wire
    for fx in (88, 112):
        ell(fx, 180, 9, 6)
        ell(fx - 8, 186, 4, 4)
        ell(fx + 8, 186, 4, 4)
    # the telephone wire (gold, a slight sag) and its insulator ends
    extras.append((bb.bezier(T(-90, 176), T(10, 196), T(190, 196), T(290, 176), 50), 3.0))
    extras.append((bb.bezier(T(-90, 190), T(10, 210), T(190, 210), T(290, 190), 50), 1.6))
    for ex, ey in ((-90, 176), (290, 176)):
        px_, py_ = T(ex, ey)
        dots.append((px_, py_, 4.4 * s / 0.6))
    return m, extras, dots


def _mascot(kind, x, y, s=1.0):
    if kind == "parrot":
        return _parrot(x, y, s)
    return _original_mascot(kind, x, y, s)


bb.mascot_mask = _mascot


# ---- parts drawn for this board (top view, page coordinates, same tools as bent_board) -----------------------------
def transformer(d, x, y, w, h, lines):
    """A small line transformer: laminated E-I core with the winding showing in the window, four pins."""
    for k in (-1, 1):
        for j in (-1, 1):
            px, py = x + k * (w / 2 - 8), y + j * (h / 2 + 8)
            bb.leads(d, (px, y + j * h / 2), (px, py), 2.4)
            bb.solder_joint(d, px, py, 4.5)
    d.rounded_rectangle([P(x - w / 2), P(y - h / 2), P(x + w / 2), P(y + h / 2)], radius=P(3), fill=(58, 60, 66),
                        outline=(26, 26, 30), width=PW(1.2))
    for k in range(1, 9):                                                # laminations
        yy = y - h / 2 + h * k / 9
        d.line(pts([(x - w / 2 + 2, yy), (x + w / 2 - 2, yy)]), fill=(76, 78, 86), width=PW(0.8))
    ww, wh = w * 0.42, h * 0.62                                          # winding window
    d.rounded_rectangle([P(x - ww / 2), P(y - wh / 2), P(x + ww / 2), P(y + wh / 2)], radius=P(4), fill=(170, 84, 34),
                        outline=(96, 44, 16), width=PW(1))
    for k in range(9):
        yy = y - wh / 2 + 3 + (wh - 6) * k / 8
        d.line(pts([(x - ww / 2 + 2, yy), (x + ww / 2 - 2, yy)]), fill=(214, 128, 64), width=PW(1.2))
    f = bb.sys_font("consolab.ttf", 11)
    for k, t in enumerate(lines):
        d.text((P(x), P(y + h / 2 + 22 + k * 14)), t, font=f, fill=bb.SILK, anchor="mm")


def toroid(d, x, y, r, label):
    """The loading coil: a copper-wound toroid on the board."""
    d.ellipse([P(x - r - 3), P(y - r - 3), P(x + r + 3), P(y + r + 3)], fill=(70, 34, 10))
    d.ellipse([P(x - r), P(y - r), P(x + r), P(y + r)], fill=(186, 98, 40), outline=(96, 44, 14), width=PW(1.2))
    for k in range(44):
        a = 2 * math.pi * k / 44
        ca, sa = math.cos(a), math.sin(a)
        d.line(pts([(x + ca * r * 0.44, y + sa * r * 0.44), (x + ca * (r - 1), y + sa * (r - 1))]), fill=(222, 140, 70),
               width=PW(1.1))
    ri = r * 0.42
    d.ellipse([P(x - ri), P(y - ri), P(x + ri), P(y + ri)], fill=bb.MASKS["orange"]["sub"], outline=(96, 44, 14),
              width=PW(1))
    d.arc([P(x - r + 3), P(y - r + 3), P(x + r - 3), P(y + r - 3)], 200, 290, fill=(250, 196, 140), width=PW(2))
    bb.silk_text(d, (x - r - 10, y + r + 6), label, 13, anchor="rm")


def relay(d, x, y, w, h, label):
    """A sealed relay can (clear lid over the coil)."""
    d.rounded_rectangle([P(x - w / 2), P(y - h / 2), P(x + w / 2), P(y + h / 2)], radius=P(4), fill=(212, 216, 220),
                        outline=(110, 114, 122), width=PW(1.2))
    d.rounded_rectangle([P(x - w / 2 + 5), P(y - h / 2 + 5), P(x + w / 2 - 5), P(y + h / 2 - 5)], radius=P(3),
                        fill=(186, 192, 200))
    d.rounded_rectangle([P(x - w / 2 + 8), P(y - h / 2 + 8), P(x + w / 2 - 8), P(y - h / 2 + 12)], radius=P(2),
                        fill=(246, 248, 250))
    d.text((P(x), P(y + 3)), label, font=bb.sys_font("consolab.ttf", 11), fill=(60, 64, 72), anchor="mm")


def terminal_block(d, x, y, n, labels):
    """A green screw terminal block (cable entry), n ways."""
    w = 26 * n
    d.rounded_rectangle([P(x - w / 2), P(y - 16), P(x + w / 2), P(y + 16)], radius=P(3), fill=(40, 120, 70),
                        outline=(16, 60, 32), width=PW(1.2))
    for k in range(n):
        cx = x - w / 2 + 13 + 26 * k
        d.ellipse([P(cx - 8), P(y - 8), P(cx + 8), P(y + 8)], fill=(196, 198, 202), outline=(96, 98, 104), width=PW(1))
        d.line(pts([(cx - 5, y - 3), (cx + 5, y + 3)]), fill=(80, 82, 88), width=PW(2))
        bb.silk_text(d, (cx, y - 28), labels[k], 12, anchor="mm")


def cable(d, a, b, c, e):
    """The grey line cable coming in between the panels, its tip and ring wires to the terminal block."""
    path = bb.bezier(a, (a[0], a[1] + 30), (b[0] - 50, b[1]), b, 40)
    d.line(pts(path), fill=(70, 70, 72), width=PW(13), joint="curve")
    d.line(pts(path), fill=(120, 120, 122), width=PW(10), joint="curve")
    d.line(pts([(x - 2, y - 2) for x, y in path]), fill=(170, 170, 172), width=PW(2.4), joint="curve")
    d.rounded_rectangle([P(b[0] - 4), P(b[1] - 7), P(b[0] + 4), P(b[1] + 7)], radius=P(2), fill=(40, 40, 42))
    for (tx, ty), col in ((c, (238, 238, 232)), (e, (30, 96, 196))):
        path = bb.bezier(b, (b[0] + 30, b[1]), (tx - 20, ty + 24), (tx, ty), 30)
        d.line(pts(path), fill=tuple(int(v * 0.6) for v in col), width=PW(4.6), joint="curve")
        d.line(pts(path), fill=col, width=PW(3.4), joint="curve")


T1 = (400, 312)       # line 1
T2 = (150, 226)       # line 2
U1 = (716, 326)       # codec
L1 = (162, 402)       # loading coil
J1 = (556, 224)       # cable entry
RG = (846, 224)       # ringing generator
KD = (1104, 224)      # dial relay
KX = (356, 430)       # first exchange relay


def parts(d, lyr):
    _ = lyr
    transformer(d, T1[0], T1[1], 92, 66, ["T1  600:600", "LINE 1"])
    transformer(d, T2[0], T2[1], 70, 50, ["T2  LINE 2"])
    bb.dip(d, U1[0], U1[1], 24, 176, 54, ["LINE", "CODEC"], print_size=14)
    bb.silk_text(d, (U1[0] - 106, U1[1] + 50), "U1", 15)
    toroid(d, L1[0], L1[1], 30, "L1 88mH")
    terminal_block(d, J1[0], J1[1], 2, ["T", "R"])
    bb.silk_text(d, (J1[0] + 34, J1[1] + 2), "J1", 14)
    cable(d, (322, 140), (452, 182), (J1[0] - 13, J1[1] + 4), (J1[0] + 13, J1[1] + 4))
    # ringing generator: the big ringer capacitor and its 20 Hz oscillator can
    bb.film_box(d, RG[0] - 34, RG[1], 74, 30, "2u 250V")
    relay(d, RG[0] + 54, RG[1], 54, 40, "20Hz")
    bb.silk_text(d, (RG[0] + 10, RG[1] + 38), "RING GEN", 13, anchor="mm")
    # dial relay and the DTMF crystal
    relay(d, KD[0], KD[1], 60, 42, "DIAL")
    bb.silk_text(d, (KD[0] + 40, KD[1] - 8), "K4", 13)
    bb.crystal(d, KD[0] - 8, KD[1] + 58, "3.5795")
    # exchange relays
    for k in range(3):
        relay(d, KX[0] + k * 62, KX[1], 50, 38, "K%d" % (k + 1))
    bb.silk_text(d, (KX[0] + 62, KX[1] + 32), "EXCHANGE", 13, anchor="mm")
    bb.resistor(d, 560, 636, 362)
    bb.silk_text(d, (586, 332), "R12", 13)
    bb.electrolytic(d, 268, 418, 14, "C3 47u")
    bb.ceramic(d, U1[0] + 112, U1[1] - 36, 10, "100n")


def after(img):
    """Coffee in the cable entry: a stain around J1 and a few drops."""
    lyr = Image.new("RGBA", img.size, (0, 0, 0, 0))
    dl = ImageDraw.Draw(lyr)
    dl.ellipse([P(J1[0] - 58), P(J1[1] - 22), P(J1[0] + 46), P(J1[1] + 38)], fill=(96, 54, 18, 64))
    for (cx, cy, r) in ((J1[0] - 38, J1[1] + 24, 6.5), (J1[0] + 30, J1[1] - 16, 4.5), (486, 196, 5)):
        dl.ellipse([P(cx - r), P(cy - r), P(cx + r), P(cy + r)], fill=(120, 70, 30, 150), outline=(70, 36, 10, 170),
                   width=PW(1))
        dl.ellipse([P(cx - r * 0.55), P(cy - r * 0.6), P(cx - r * 0.05), P(cy - r * 0.15)], fill=(255, 240, 220, 190))
    img.alpha_composite(lyr.filter(ImageFilter.GaussianBlur(P(0.5))))


PRODUCT = "Linez"
TABS = ["LINE", "SHIFT", "PULSE", "TRIP", "BENT"]
ACTIVE = 4
DEMO = {"Crosstalk": (0.4, "40 %"), "Wet Cable": (0.25, "25 %"), "Ring": (0.6, "60 %"), "Dial": (0.0, "0 %"),
        "Coil": (0.5, "50 %"), "Clatter": (0.3, "30 %"), "Exchange": (1, ""), "Bend": (1, "")}

SPEC = dict(
    mask="orange",
    title="LINEZ",
    rev="REV GC-29",
    mascot=("parrot", 1012, 258, 0.6),
    seed=10,
    top=[
        dict(kind="knob", param="Crosstalk", name="Crosstalk", to=(T2[0], T2[1] - 42), pad_dx=127),
        dict(kind="knob", param="Wet Cable", name="Wet Cable", to=(J1[0], J1[1] - 40), pad_dx=213),
        dict(kind="knob", param="Ring", name="Ring", to=(RG[0] + 54, RG[1] - 36), pad_dx=239),
        dict(kind="knob", param="Dial", name="Dial", to=(KD[0], KD[1] - 37), pad_dx=121),
    ],
    bottom=[
        dict(kind="knob", param="Coil", name="Coil", to=(L1[0], L1[1] + 34), pad_dx=139),
        dict(kind="knob", param="Clatter", name="Clatter", to=(KX[0] + 62, KX[1] + 46), pad_dx=111),
        dict(kind="seg", param="Exchange", name="Exchange", options=["STEP", "XBAR", "DIGI"]),
        dict(kind="toggle", param="Bend", name="BEND"),
    ],
    traces=[
        [(J1[0] - 13, J1[1] + 16), (J1[0] - 13, 256), (T1[0] + 38, 256), (T1[0] + 38, T1[1] - 41)],    # J1 -> T1
        [(T1[0] + 38, T1[1] + 41), (T1[0] + 38, 362), (560, 362)],                                       # T1 -> R12
        [(636, 362), (U1[0] - 60, 362), (U1[0] - 60, U1[1] + 39)],                                       # R12 -> U1
        [(T1[0] - 38, T1[1] + 41), (T1[0] - 38, 402), (L1[0] + 36, 402)],                                # T1 -> L1
        [(U1[0] + 76, U1[1] + 39), (U1[0] + 76, 384), (KD[0] - 8, 384), (KD[0] - 8, KD[1] + 70)],        # U1 -> Y1
        [(T2[0] + 27, T2[1] + 33), (T2[0] + 27, 280), (T1[0] - 60, 280)],                                # line 2 (open)
        [(KX[0] + 124, KX[1]), (U1[0] - 76, KX[1]), (U1[0] - 76, U1[1] + 39)],                           # relays -> U1
    ],
    parts=parts,
    wires=[
        ((T2[0] + 27, T2[1] - 33), (236, 166), (300, 226), (T1[0] - 38, T1[1] - 41), (60, 160, 236)),          # CROSSTALK
        ((RG[0] - 70, RG[1] + 12), (740, 262), (640, 262), (J1[0] + 13, J1[1] + 16), (240, 200, 40)),          # RING
        ((KD[0] - 30, KD[1] + 14), (1030, 300), (880, 300), (U1[0] + 76, U1[1] - 39), (236, 236, 236)),        # DIAL
    ],
    leads=[((L1[0] + 24, L1[1] - 18), (T1[0] - 38, T1[1] + 41), -60, -110, (220, 40, 40), 50),             # COIL pot
           ((KX[0] + 124, KX[1] - 19), (568, 362), -80, -112, (40, 40, 44), 30)],                            # CLATTER tap
    glue=[(232, 184, 16, 11), (956, 300, 14, 10)],
    kapton=[(U1[0] + 64, U1[1] - 8, 30, 14, 18, 21)],
    sticker=(1196, 300),
    notes=[
        (60, 288, "party line", 19, -4),
        (590, 164, "coffee", 19, 5),
        (606, 184, "in the duct", 19, 5),
        (930, 160, "ring ring", 19, -4),
        (1150, 160, "pulse dial", 18, 4),
        (22, 334, "squeeze the coil", 19, -4),
        (520, 452, "relay chatter", 19, 3),
        (1140, 444, "flip it", 20, -5),
    ],
    skulls=[(1240, 380, 9)],
    stars=[(318, 196), (1244, 446)],
    tag=(978, 434),
    legend=(604, 404),
    after=after,
)
