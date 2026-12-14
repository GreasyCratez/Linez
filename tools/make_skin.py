#!/usr/bin/env python3
"""Linez skin: writes Plugin Skins (TUI.json, Q-Links.json, every PNG) from code, plus screen previews.

The look is a rack-mounted 1970s telephone line simulator test set: a mustard lacquered faceplate between two rack
ears (slotted mounting holes, rack screws), black condensed print, rounded section boxes, black knurled knobs with
spun-aluminium caps, chrome bat toggles with ON / OFF printed above and below, push buttons in chrome hex bezels, a red
jewel lamp, a switchboard LINE PATCH jackfield (line lamps, designation strips, a red patch cord that follows the line
selector), the black LINE SELECTOR plate, and a dark modulation strip. Every value readout is a small black window,
like the set's mechanical frequency counter. (Until 1.1.1 the LINE page had a VU meter; it read as a compressor.)

Five tabs (function keys), Q-Links in rows of four (RowTopDown), knobs left, switches in a bay on the right:
  LINE    FEEDBACK LOOP (Feedback, LP, Delay, Div) / LINE SELECTOR + filters (Line, Width, HP Q, LP Q) /
          LEVEL (Input, Mix, Output, Limiter). Bay: the LINE PATCH jackfield (the cord runs from IN to the chosen line's
          jack and lights its lamp; tapping a line jack picks that line), the name plate.
  SHIFT   PHASE JITTER + FREQ SHIFT / 2ND-NONLIN DIST-3RD + RANDOM NOISE / LINE CHARACTER (Stereo, Codec, Drift, 2x).
          Bay: the on/off and polarity toggles of each row.
  PULSE   PULSE SEQUENCER (Rate, Div, Length, Vol); bay: Pulses on + lamp, Trigger; below, the eight step toggles
          with a lamp row that shows the sequence length.
  TRIP    the dark modulation strip: TRIP (Speed, Div, Wave, Trip on) with the wave window, two rows of modulation
          depths, and the PHASE HIT / AMP HIT / DROP OUT buttons.
  BENT    the circuit-bent line card (tools/bent_board.py, unmodified, driven by tools/bent_spec.py).

No native MenuOverlay anywhere (it is blank on the MPC): choice parameters are knobs with a value readout
(KnobOverlay on double tap), toggles, or the LINE SELECTOR's tappable legends.

One layout table drives the TUI.json, the Q-Link rectangles and the preview renders, so the previews show exactly the
geometry the MPC gets (the MPC draws the live value text itself in Titillium Web; previews use Barlow).

Usage:  make_skin.py <build/params.json> <out skins dir> [--preview <dir>] [--screenshot <png>]
Fonts: only tools/fonts (SIL Open Font License): Barlow Semi Condensed, Sedgwick Ave.
"""
import argparse
import json
import math
import os
import shutil
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(os.environ.get("MPC_SDK") or os.path.join(HERE, "..", "..", ".."), "tools"))
from gen_ui import (Obj, obj, dump_json, entry, component_definition, action, knob_filmstrip_data,  # noqa: E402
                    button_data, knob_overlay_data, overlay_component)
import bent_spec   # noqa: E402  (registers the orange mask and the parrot with bent_board first)
import bent_board  # noqa: E402

FONT_SEMI = os.path.join(HERE, "fonts", "BarlowSemiCondensed-SemiBold.ttf")
FONT_MED = os.path.join(HERE, "fonts", "BarlowSemiCondensed-Medium.ttf")
FONT_MARK = os.path.join(HERE, "fonts", "SedgwickAve-Regular.ttf")

# ------------------------------------------------------------------------------------------------------------------
# Parameters: a mirror of src/Linez.cpp (checked against build/params.json)
# ------------------------------------------------------------------------------------------------------------------
PARAMS = ["Output", "Input", "Mix", "Limiter", "Line", "Width", "HP Q", "LP Q", "Feedback", "FB LP",
          "Noise", "Noise Env", "Jitter", "Jitter Deg", "Jitter Hz", "Shift", "Shift Dir", "Shift Hz", "Leakage",
          "2nd On", "2nd Dist", "3rd On", "3rd Dist", "3rd Pol", "Pulses", "Pulse Trig", "Pulse Rate", "Pulse Div",
          "Pulse Len", "Pulse Vol"] + ["Step %d" % k for k in range(1, 9)] + \
         ["Trip", "Trip Wave", "Trip Div", "Trip Speed", "Mod Jitter", "Mod Shift", "Mod 2nd", "Mod 3rd", "Mod FB",
          "Mod Noise", "Phase Hit", "Amp Hit", "Drop Out", "Diode Drift", "Oversample", "Stereo", "Loop Div",
          "Loop Delay", "Auto Hits", "Codec", "Hum", "Hum Freq",
          "Crosstalk", "Wet Cable", "Ring", "Dial", "Coil", "Clatter", "Exchange", "Bend"]
P = {n: i for i, n in enumerate(PARAMS)}
DIVS = ["1/64", "1/32T", "1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8", "1/4T", "1/8D", "1/4", "1/2T", "1/4D",
        "1/2", "1/2D", "1/1", "2/1"]
CHOICES = {"Line": ["A", "B", "C", "D", "Out"], "Shift Dir": ["Down", "Up"], "3rd Pol": ["-", "+"],
           "Pulse Trig": ["Free", "Sync"], "Pulse Div": DIVS,
           "Trip Wave": ["Sine", "Triangle", "Saw Up", "Saw Down", "Square", "S&H", "Drift"],
           "Trip Div": ["Free"] + DIVS, "Oversample": ["Off", "2x"], "Loop Div": ["Free"] + DIVS,
           "Codec": ["Off", "uLaw", "6bit", "4bit"], "Hum Freq": ["50 Hz", "60 Hz"], "Exchange": ["Step", "Xbar", "Digi"]}
BOOLS = ["Limiter", "Noise Env", "Jitter", "Shift", "2nd On", "3rd On", "Pulses"] + ["Step %d" % k for k in range(1, 9)] + \
        ["Trip", "Phase Hit", "Amp Hit", "Drop Out", "Diode Drift", "Bend"]
RANGES = {"Output": (-24, 12), "Input": (-24, 24), "Mix": (0, 100), "Width": (0, 100), "HP Q": (0.5, 10, "log"),
          "LP Q": (0.5, 10, "log"), "Feedback": (0, 150), "FB LP": (100, 20000, "log"), "Noise": (0, 100),
          "Jitter Deg": (0, 180), "Jitter Hz": (0.1, 300, "log"), "Shift Hz": (0, 2000, "skew", 0.3),
          "Leakage": (0, 100), "2nd Dist": (0, 100), "3rd Dist": (0, 100), "Pulse Rate": (0.1, 50, "log"),
          "Pulse Len": (1, 8), "Pulse Vol": (0, 100), "Trip Speed": (0.01, 30, "log"), "Stereo": (0, 100),
          "Loop Delay": (0, 1000, "skew", 0.4), "Auto Hits": (0, 100), "Hum": (0, 100)}
BIPOLAR = ["Mod Jitter", "Mod Shift", "Mod 2nd", "Mod 3rd", "Mod FB", "Mod Noise"]
for _m in BIPOLAR:
    RANGES[_m] = (-100, 100)


def H(name):
    return "Parameter %d" % P[name]


# ------------------------------------------------------------------------------------------------------------------
# Palette (sampled from photos of the test set and of the software unit)
# ------------------------------------------------------------------------------------------------------------------
MUSTARD = (204, 150, 54)
MUSTARD_TOP = (210, 156, 60)
MUSTARD_BOT = (196, 142, 48)
PRINT = (36, 25, 12)          # black print, a little warm
PRINT_SOFT = (92, 62, 22)
RED = (204, 40, 32)           # the one accent: lamps, step 1, the binding post
TRIP_BG_TOP, TRIP_BG_BOT = (46, 43, 39), (34, 32, 29)
CREAM = (238, 228, 204)
CREAM_SOFT = (176, 166, 146)
AMBER = (255, 178, 52)
WIN = (20, 18, 16)            # readout windows
VALUE_TEXT = (244, 234, 206)
W, HT = 1280, 628
SS = 4                        # supersampling for assets
BGS = 2                       # supersampling for backgrounds

# ------------------------------------------------------------------------------------------------------------------
# Geometry: three bands of Q-Link rows on the left, a bay on the right
# ------------------------------------------------------------------------------------------------------------------
KS = 84                       # knob film strip size
CW, CH = 144, 152             # knob cell (name, knob, readout)
NAME_DY = 13                  # printed name centre, from the cell top
KNOB_DY = 30                  # knob top, from the cell top
VAL_DY, VAL_W, VAL_H = 124, 108, 26
COLS = [116, 306, 496, 686]   # cell centres of a row of four
ROW_TOP = [36, 242, 448]      # cell tops of the three rows
PAD_X, PAD_T, PAD_B = 20, 24, 14   # Q-Link rectangle = the row's black frame: this far around the row's controls
QPAD = PAD_X
BAY_X0, BAY_X1 = 806, 1266    # the switch bay
TOG_W, TOG_H = 64, 86         # bat toggle image
PUSH = 96                     # hit buttons
LAMP = 34


def rgba(rgb, a=255):
    return tuple(rgb) + (a,)


def argb(rgb, a=255):
    return "%02x%02x%02x%02x" % ((a,) + tuple(rgb))


def mix(c1, c2, t):
    return tuple(int(round(a + (b - a) * t)) for a, b in zip(c1, c2))


def font(path, size):
    return ImageFont.truetype(path, int(round(size)))


# ------------------------------------------------------------------------------------------------------------------
# Layout table: one list of widgets per tab
#   knob    param, cx, top, [row], [readout] -> a knob cell (name, knob, readout window)
#   tog     param, cx, top, labels (up, down), name, [row] -> a bat toggle cell (name, up label, toggle, down label)
#   push    param, cx, cy, name -> a latching push button in a hex bezel
#   lamp    param, cx, cy -> a jewel lamp following a bool
#   radio   param, idx, n, x, y, w, h, text -> one tappable legend of the LINE SELECTOR (text "": an invisible
#           tap area over a LINE PATCH jack)
#   plate   x, y, w, h, img -> a static image child (the LINE SELECTOR plate)
#   strip   param, x, y, w, h, img, frames -> an image film strip (patch cord, wave window, length lamps)
# ------------------------------------------------------------------------------------------------------------------
def knob(param, col, row, name=None, readout="window"):
    return dict(kind="knob", param=param, cx=COLS[col], top=ROW_TOP[row], row=row, name=name or param.upper(),
                readout=readout)


def tog(param, cx, top, up, down, name, row=None, wide=False):
    return dict(kind="tog", param=param, cx=cx, top=top, up=up, down=down, name=name, row=row, wide=wide)


LINE_PLATE = (44, ROW_TOP[1] - 6, 184, CH + 12)       # x, y, w, h
LINE_KNOB_C = (LINE_PLATE[0] + 96, LINE_PLATE[1] + 80)
LINE_LEG_R = 61
LINE_ANG = [150, 190, 230, 270, 310]                  # pointer angles (PIL degrees) of A, B, C, D, Out


def line_widgets():
    ws = [knob("Feedback", 0, 0), knob("FB LP", 1, 0, "LP"), knob("Loop Delay", 2, 0, "DELAY"),
          knob("Loop Div", 3, 0, "DIV")]
    x, y, w, h = LINE_PLATE
    ws.append(dict(kind="plate", x=x, y=y, w=w, h=h, img="line_plate.png", row=1))
    ws.append(dict(kind="sel", param="Line", cx=LINE_KNOB_C[0], cy=LINE_KNOB_C[1], row=1))
    for k, t in enumerate(["A", "B", "C", "D", "OUT"]):
        a = math.radians(LINE_ANG[k])
        lx, ly = LINE_KNOB_C[0] + math.cos(a) * LINE_LEG_R, LINE_KNOB_C[1] + math.sin(a) * LINE_LEG_R
        bw = 46 if t == "OUT" else 34
        ws.append(dict(kind="radio", param="Line", idx=k, n=5, x=int(lx - bw / 2), y=int(ly - 14), w=bw, h=28, text=t,
                       img="line_%d" % k, row=1))
    ws += [knob("Width", 1, 1), knob("HP Q", 2, 1), knob("LP Q", 3, 1)]
    ws += [knob("Input", 0, 2), knob("Mix", 1, 2), knob("Output", 2, 2),
           tog("Limiter", COLS[3] - 18, ROW_TOP[2], "ON", "OFF", "LIMITER", row=2),
           dict(kind="lamp", param="Limiter", cx=COLS[3] + 52, cy=ROW_TOP[2] + 83, row=2)]
    x, y, w, h = PATCH_STRIP
    ws.append(dict(kind="strip", param="Line", x=x, y=y, w=w, h=h, img="patch_cord.png", frames=5))
    for k in range(5):                         # tap a line jack to patch that line (after the strip: on top of it)
        ws.append(dict(kind="radio", param="Line", idx=k, n=5, x=JACK_X[k] - JACK_TAP // 2, y=JY1 - JACK_TAP // 2,
                       w=JACK_TAP, h=JACK_TAP, text="", img="jack_tap"))
    return ws


# The LINE PATCH jackfield in the LINE page's bay (replaces the VU meter of 1.1.0)
PATCH = (836, 22, 410, 272)                    # panel x, y, w, h
JACK_X = [PATCH[0] + 65 + 70 * k for k in range(5)]
LAMP_Y, JY1, JY2 = 56, 124, 204                # line lamps, line jacks (A B C D OUT), set jacks (IN MON TONE LOOP GND)
DESIG1, DESIG2 = (75, 97), (155, 177)          # designation strips (y0, y1)
PATCH_STRIP = (PATCH[0] + 6, 38, PATCH[2] - 12, 250)
JACK_TAP = 48
EAR = 18                                       # rack ear width, every page


def bay_cols(n, x0=BAY_X0 + 14, x1=BAY_X1 - 14):
    step = (x1 - x0) / n
    return [int(x0 + step * (k + 0.5)) for k in range(n)]


def shift_widgets():
    ws = [knob("Jitter Deg", 0, 0, "DEG"), knob("Jitter Hz", 1, 0, "FREQ"), knob("Shift Hz", 2, 0, "HZ", readout="counter"),
          knob("Leakage", 3, 0)]
    c = bay_cols(3)
    ws += [tog("Jitter", c[0], ROW_TOP[0], "ON", "OFF", "JITTER"), tog("Shift", c[1], ROW_TOP[0], "ON", "OFF", "SHIFT"),
           tog("Shift Dir", c[2], ROW_TOP[0], "+", "\u2212", "DIRECTION")]
    ws += [knob("2nd Dist", 0, 1, "2ND"), knob("3rd Dist", 1, 1, "3RD"), knob("Noise", 2, 1), knob("Hum", 3, 1)]
    c = bay_cols(5)
    ws += [tog("2nd On", c[0], ROW_TOP[1], "ON", "OFF", "2ND"), tog("3rd On", c[1], ROW_TOP[1], "ON", "OFF", "3RD"),
           tog("3rd Pol", c[2], ROW_TOP[1], "+", "\u2212", "3RD POL"), tog("Noise Env", c[3], ROW_TOP[1], "ON", "OFF", "ENV"),
           tog("Hum Freq", c[4], ROW_TOP[1], "60", "50", "HUM HZ")]
    ws += [knob("Stereo", 0, 2), knob("Codec", 1, 2),
           tog("Diode Drift", COLS[2], ROW_TOP[2], "ON", "OFF", "DIODE DRIFT", row=2, wide=True),
           tog("Oversample", COLS[3], ROW_TOP[2], "2X", "OFF", "OVERSAMPLE", row=2, wide=True)]
    return ws


STEP_X = [250 + 136 * k for k in range(8)]
STEP_TOP = 266
STEP_W, STEP_H = 92, 124
LEN_STRIP = (STEP_X[0] - 40, STEP_TOP + 240, STEP_X[7] - STEP_X[0] + 80, 32)


def pulse_widgets():
    ws = [knob("Pulse Rate", 0, 0, "RATE"), knob("Pulse Div", 1, 0, "DIV"), knob("Pulse Len", 2, 0, "LENGTH"),
          knob("Pulse Vol", 3, 0, "VOL")]
    c = bay_cols(2, BAY_X0 + 40, BAY_X1 - 30)
    ws += [tog("Pulses", c[0] - 22, ROW_TOP[0], "ON", "OFF", "PULSES"),
           dict(kind="lamp", param="Pulses", cx=c[0] + 40, cy=ROW_TOP[0] + 83),
           tog("Pulse Trig", c[1], ROW_TOP[0], "SYNC", "FREE", "TRIGGER")]
    for k in range(8):
        ws.append(dict(kind="step", param="Step %d" % (k + 1), cx=STEP_X[k], top=STEP_TOP, n=k))
    x, y, w, h = LEN_STRIP
    ws.append(dict(kind="strip", param="Pulse Len", x=x, y=y, w=w, h=h, img="len_lamps.png", frames=8))
    return ws


WAVE_WIN = (BAY_X0 + 56, ROW_TOP[0] + 12, 300, 120)
HITS_BOX = (COLS[2] + CW // 2 + PAD_X + 16, BAY_X1 - 16)
HIT_X = bay_cols(3, HITS_BOX[0] + 20, HITS_BOX[1] - 20)


def trip_widgets():
    ws = [knob("Trip Speed", 0, 0, "SPEED"), knob("Trip Div", 1, 0, "DIV"), knob("Trip Wave", 2, 0, "WAVE"),
          tog("Trip", COLS[3] - 18, ROW_TOP[0], "ON", "OFF", "TRIP", row=0),
          dict(kind="lamp", param="Trip", cx=COLS[3] + 52, cy=ROW_TOP[0] + 83, row=0)]
    x, y, w, h = WAVE_WIN
    ws.append(dict(kind="strip", param="Trip Wave", x=x, y=y, w=w, h=h, img="wave_window.png", frames=7))
    ws += [knob("Mod Jitter", 0, 1, "JITTER"), knob("Mod Shift", 1, 1, "SHIFT"), knob("Mod 2nd", 2, 1, "2ND DIST"),
           knob("Mod 3rd", 3, 1, "3RD DIST")]
    ws += [knob("Mod FB", 0, 2, "FEEDBACK"), knob("Mod Noise", 1, 2, "NOISE"), knob("Auto Hits", 2, 2, "AUTO HITS")]
    for k, (p, n) in enumerate((("Phase Hit", "PHASE HIT"), ("Amp Hit", "AMP HIT"), ("Drop Out", "DROP OUT"))):
        ws.append(dict(kind="push", param=p, cx=HIT_X[k], cy=ROW_TOP[2] + 92, name=n))
    return ws


def is_trip(tab):
    return tab == "TRIP"


# ------------------------------------------------------------------------------------------------------------------
# Widget bounds (what the TUI gets) and the Q-Link rectangles derived from them
# ------------------------------------------------------------------------------------------------------------------
def bounds_of(wd):
    k = wd["kind"]
    if k == "knob":
        return (wd["cx"] - CW // 2, wd["top"], CW, CH)
    if k == "sel":
        return (wd["cx"] - KS // 2, wd["cy"] - KS // 2, KS, KS)
    if k == "tog":
        tw = CW if wd.get("wide") else TOG_W
        return (wd["cx"] - tw // 2, wd["top"] + 40, tw, TOG_H)
    if k == "step":
        return (wd["cx"] - STEP_W // 2, wd["top"] + 74, STEP_W, STEP_H)
    if k == "push":
        return (wd["cx"] - PUSH // 2, wd["cy"] - PUSH // 2, PUSH, PUSH)
    if k == "lamp":
        return (wd["cx"] - LAMP // 2, wd["cy"] - LAMP // 2, LAMP, LAMP)
    if k in ("radio", "plate", "strip"):
        return (wd["x"], wd["y"], wd["w"], wd["h"])
    raise ValueError(k)


def row_extent(widgets, row):
    bs = [bounds_of(w) for w in widgets if w.get("row") == row]
    return (min(b[0] for b in bs), min(b[1] for b in bs), max(b[0] + b[2] for b in bs), max(b[1] + b[3] for b in bs))


def qrects(widgets):
    """One rectangle per Q-Link row, PAD_X / PAD_T / PAD_B around the row's controls. Rows of a tab that are nearly
    the same width share one left and right edge (still within the validator's 12 px evenness), so the frames line up."""
    rows = sorted({w["row"] for w in widgets if w.get("row") is not None})
    ext = {r: row_extent(widgets, r) for r in rows}
    out = []
    for r in rows:
        x0, y0, x1, y1 = ext[r]
        peers = [ext[q] for q in rows if abs(ext[q][0] - x0) <= 10 and abs(ext[q][2] - x1) <= 10]
        x0, x1 = min(p[0] for p in peers), max(p[2] for p in peers)
        out.append((x0 - PAD_X, y0 - PAD_T, x1 - x0 + 2 * PAD_X, y1 - y0 + PAD_T + PAD_B))
    return out


def check_layout(tab, widgets):
    """Every rectangle encloses its own row evenly (the validator's rule) and cuts nothing else."""
    rects = qrects(widgets)
    rows = sorted({w["row"] for w in widgets if w.get("row") is not None})
    for r, (rx, ry, rw, rh) in zip(rows, rects):
        x0, y0, x1, y1 = row_extent(widgets, r)
        gl, gt, gr, gb = x0 - rx, y0 - ry, rx + rw - x1, ry + rh - y1
        if abs(gl - gr) > 12 or abs(gt - gb) > 12:
            sys.exit("make_skin: %s Q-Link rectangle %d is uneven (%d %d %d %d)" % (tab, r + 1, gl, gt, gr, gb))
    for w in widgets:
        x, y, ww, hh = bounds_of(w)
        if x < 0 or y < 0 or x + ww > W or y + hh > HT:
            sys.exit("make_skin: %s %s runs off the tab" % (tab, w.get("param", w["kind"])))
        for ri, (rx, ry, rw, rh) in enumerate(rects):
            ix = min(x + ww, rx + rw) - max(x, rx)
            iy = min(y + hh, ry + rh) - max(y, ry)
            if ix > 0 and iy > 0:
                inside = x >= rx and y >= ry and x + ww <= rx + rw and y + hh <= ry + rh
                if not inside:
                    sys.exit("make_skin: %s Q-Link rectangle %d cuts %s" % (tab, ri + 1, w.get("param", w["kind"])))
                if w.get("row") != rows[ri]:
                    sys.exit("make_skin: %s Q-Link rectangle %d encloses %s, which is not in its row"
                             % (tab, ri + 1, w.get("param", w["kind"])))
    for r in rects:
        if r[0] < 4 or r[1] < 4 or r[0] + r[2] > W - 4 or r[1] + r[3] > HT - 4:
            sys.exit("make_skin: %s Q-Link rectangle %s too close to the tab edge" % (tab, r))


# ------------------------------------------------------------------------------------------------------------------
# Drawing helpers
# ------------------------------------------------------------------------------------------------------------------
class Pane:
    """A drawing surface at BGS x the page size; every coordinate passed in is in page pixels. Translucent colours
    are blended over what is already there (Pillow's ImageDraw would overwrite the pixels, alpha and all)."""

    def __init__(self, img, s=BGS):
        self.im = img
        self.s = s
        self.d = ImageDraw.Draw(img)

    def p(self, v):
        return v * self.s

    def box(self, b):
        return [self.p(b[0]), self.p(b[1]), self.p(b[2]), self.p(b[3])]

    def _paint(self, colour, op):
        """op(draw, value) draws one shape; opaque colours go straight in, translucent ones through a mask."""
        if colour is None:
            return
        colour = tuple(colour)
        if len(colour) == 3 or colour[3] == 255:
            op(self.d, colour if self.im.mode == "RGBA" or len(colour) == 3 else colour[:3])
            return
        m = Image.new("L", self.im.size, 0)
        op(ImageDraw.Draw(m), 255)
        bb = m.getbbox()
        if not bb:
            return
        a = colour[3]
        solid = colour[:3] + ((255,) if self.im.mode == "RGBA" else ())
        self.im.paste(solid, bb, m.crop(bb).point(lambda v: v * a // 255))

    def rrect(self, b, r, fill=None, outline=None, width=1.0):
        bx, rad = self.box(b), self.p(r)
        self._paint(fill, lambda d, v: d.rounded_rectangle(bx, radius=rad, fill=v))
        if outline:
            wd = max(1, int(round(self.p(width))))
            self._paint(outline, lambda d, v: d.rounded_rectangle(bx, radius=rad, outline=v, width=wd))

    def ellipse(self, cx, cy, r, fill=None, outline=None, width=1.0, ry=None):
        ry = r if ry is None else ry
        bx = self.box((cx - r, cy - ry, cx + r, cy + ry))
        self._paint(fill, lambda d, v: d.ellipse(bx, fill=v))
        if outline:
            wd = max(1, int(round(self.p(width))))
            self._paint(outline, lambda d, v: d.ellipse(bx, outline=v, width=wd))

    def arc(self, b, a0, a1, fill, width=1.0):
        bx, wd = self.box(b), max(1, int(round(self.p(width))))
        self._paint(fill, lambda d, v: d.arc(bx, a0, a1, fill=v, width=wd))

    def polygon(self, points, fill):
        pts_ = [(self.p(x), self.p(y)) for x, y in points]
        self._paint(fill, lambda d, v: d.polygon(pts_, fill=v))

    def line(self, points, fill, width=1.0):
        pts_ = [(self.p(x), self.p(y)) for x, y in points]
        wd = max(1, int(round(self.p(width))))
        self._paint(fill, lambda d, v: d.line(pts_, fill=v, width=wd, joint="curve"))

    def text(self, xy, text, size, fill, path=FONT_SEMI, anchor="mm", track=0.0):
        f = font(path, self.p(size))
        if not track:
            self._paint(fill, lambda d, v: d.text((self.p(xy[0]), self.p(xy[1])), text, font=f, fill=v, anchor=anchor))
            return
        widths = [self.d.textlength(ch, font=f) for ch in text]
        total = sum(widths) + self.p(track) * (len(text) - 1)
        if anchor[0] == "m":
            x0 = self.p(xy[0]) - total / 2
        elif anchor[0] == "r":
            x0 = self.p(xy[0]) - total
        else:
            x0 = self.p(xy[0])

        def op(d, v):
            x = x0
            for ch, wch in zip(text, widths):
                d.text((x, self.p(xy[1])), ch, font=f, fill=v, anchor="l" + anchor[1])
                x += wch + self.p(track)
        self._paint(fill, op)

    def text_width(self, text, size, path=FONT_SEMI, track=0.0):
        f = font(path, self.p(size))
        return (sum(self.d.textlength(ch, font=f) for ch in text) + self.p(track) * (len(text) - 1)) / self.s


def crate_mark(im, x, y, s, col, a=255):
    """Our mark's record crate, filled: two sleeves standing in a slatted crate with a hand hole. Top left at x, y; it
    is 32 x 30 units of s pixels. Drawn at 4 x into a mask and laid on im (RGB or RGBA) in col."""
    k = 4
    u = s * k
    w, h = int(32 * u) + k, int(30 * u) + k
    m = Image.new("L", (w, h), 0)
    md = ImageDraw.Draw(m)
    md.rectangle([6 * u, 0, 26 * u, 6 * u], fill=255)                                     # the sleeves
    md.rectangle([2 * u, 4 * u, 30 * u, 10 * u], fill=255)
    md.rectangle([0, 9 * u, 32 * u, 30 * u], fill=255)                                     # the crate
    for j in range(3):
        md.rectangle([3 * u, (13 + j * 6) * u, 29 * u, (14.5 + j * 6) * u], fill=0)         # slats
    md.rounded_rectangle([11 * u, 11 * u, 21 * u, 14 * u], radius=u, fill=0)              # hand hole
    m = m.resize((max(1, w // k), max(1, h // k)), Image.LANCZOS)
    m = m.point(lambda v: v * a // 255)
    pos = (int(round(x)), int(round(y)))
    if im.mode == "RGBA":
        lay = Image.new("RGBA", m.size, tuple(col[:3]) + (0,))
        lay.putalpha(m)
        im.alpha_composite(lay, pos)
    else:
        im.paste(tuple(col[:3]), pos + (pos[0] + m.width, pos[1] + m.height), m)


def gc_mark(pn, xy, size, col, track=3.0):
    """Our mark on a Pane: the record crate and GREASYCRATEZ in capitals, centred on xy (page pixels)."""
    tw = pn.text_width("GREASYCRATEZ", size, track=track)
    cs = size * 0.034
    gap = size * 0.45
    x0 = xy[0] - (32 * cs + gap + tw) / 2
    crate_mark(pn.im, pn.p(x0), pn.p(xy[1] - 15 * cs - size * 0.06), pn.p(cs), col)
    pn.text((x0 + 32 * cs + gap, xy[1]), "GREASYCRATEZ", size, rgba(col), anchor="lm", track=track)

def over(im, op):
    """Draw translucent detail onto an RGBA asset by compositing a layer (ImageDraw would punch holes in it)."""
    lay = Image.new("RGBA", im.size, (0, 0, 0, 0))
    op(ImageDraw.Draw(lay))
    im.alpha_composite(lay)


def lacquer(w, h, top, bot, seed, grain=1.6, mottle=3.0, vign=0.07):
    """A painted panel: vertical gradient, soft mottling, fine grain, a gentle vignette (at BGS)."""
    rng = np.random.default_rng(seed)
    W2, H2 = w * BGS, h * BGS
    t = np.linspace(0, 1, H2, dtype=np.float32)[:, None, None]
    a = np.array(top, np.float32)[None, None, :] * (1 - t) + np.array(bot, np.float32)[None, None, :] * t
    a = np.repeat(a, W2, axis=1)
    low = Image.fromarray(np.uint8(np.clip(rng.normal(128, 40, (H2 // 16 + 2, W2 // 16 + 2)), 0, 255)))
    low = np.asarray(low.resize((W2, H2), Image.BICUBIC).filter(ImageFilter.GaussianBlur(BGS * 10)), np.float32)
    low = (low - low.mean()) / (low.std() + 1e-6)
    a += low[..., None] * mottle
    a += rng.normal(0, grain, (H2, W2, 1)).astype(np.float32)
    yy, xx = np.mgrid[0:H2, 0:W2].astype(np.float32)
    v = 1.0 - vign * (((xx / W2 - 0.5) * 1.7) ** 2 + ((yy / H2 - 0.5) * 1.7) ** 2)
    gloss = np.exp(-(((xx - W2 * 0.3) / (W2 * 0.5)) ** 2 + ((yy + H2 * 0.1) / (H2 * 0.6)) ** 2)) * 7
    a = a * v[..., None] + gloss[..., None]
    out = np.concatenate([np.clip(a, 0, 255), np.full((H2, W2, 1), 255, np.float32)], axis=2)
    return Image.fromarray(np.uint8(out))


def screw(pn, cx, cy, r=7, ang=30):
    pn.ellipse(cx + 0.6, cy + 1.2, r + 1, fill=(0, 0, 0, 70))
    pn.ellipse(cx, cy, r, fill=(170, 170, 168), outline=(88, 86, 82), width=1)
    pn.ellipse(cx - r * 0.2, cy - r * 0.25, r * 0.6, fill=(206, 206, 202))
    a = math.radians(ang)
    dx, dy = math.cos(a) * r * 0.8, math.sin(a) * r * 0.8
    pn.line([(cx - dx, cy - dy), (cx + dx, cy + dy)], (70, 68, 64), 1.6)


def section_box(base, b, title, colour, title_size=15, radius=12, width=2.0):
    """A rounded section frame with its title printed inside the top edge (Q-Link rows: the frame IS the Q-Link
    rectangle, so the MPC's orange bank frame lands exactly on it)."""
    pn = Pane(base)
    pn.rrect(b, radius, outline=rgba(colour), width=width)
    if title:
        pn.text(((b[0] + b[2]) / 2, b[1] + 13), title, title_size, rgba(colour), track=2.4)


def row_frame(base, rect, sections, colour):
    """The frame of one Q-Link row: rect (x, y, w, h); sections: [(title, x0, x1)] headings inside the top edge, with
    a thin divider between neighbouring sections."""
    x, y, w, h = rect
    pn = Pane(base)
    pn.rrect((x, y, x + w, y + h), 12, outline=rgba(colour), width=2.0)
    for k, (title, sx0, sx1) in enumerate(sections):
        if title:
            pn.text(((sx0 + sx1) / 2, y + 13), title, 15, rgba(colour), track=2.4)
        if k > 0:
            dx = (sections[k - 1][2] + sx0) / 2
            pn.line([(dx, y + 10), (dx, y + h - 10)], rgba(colour, 150), 1.2)


def col_span(c0, c1):
    return (COLS[c0] - CW / 2, COLS[c1] + CW / 2)


def ticks_around(pn, cx, cy, r0, r1, colour, n=11, sweep=300.0, start=120.0, major=(0, 5, 10), labels=None,
                 label_r=None, label_size=13):
    for k in range(n):
        a = math.radians(start + sweep * k / (n - 1))
        rr = r1 + (3 if k in major else 0)
        pn.line([(cx + math.cos(a) * r0, cy + math.sin(a) * r0), (cx + math.cos(a) * rr, cy + math.sin(a) * rr)],
                colour, 2.0 if k in major else 1.3)
    if labels:
        lr = label_r or (r1 + 12)
        for frac, t in labels:
            a = math.radians(start + sweep * frac)
            pn.text((cx + math.cos(a) * lr, cy + math.sin(a) * lr), t, label_size, colour, path=FONT_MED)


def readout_window(pn, x, y, w, h, dark_panel=False):
    pn.rrect((x - 1, y - 1, x + w + 1, y + h + 2), 7, fill=(255, 236, 190, 70) if not dark_panel else (90, 84, 76, 120))
    pn.rrect((x, y, x + w, y + h), 6, fill=rgba(WIN), outline=(0, 0, 0, 200), width=1.0)
    pn.rrect((x + 2, y + 1.5, x + w - 2, y + 5), 3, fill=(0, 0, 0, 120))


def counter_window(pn, x, y, w, h):
    """The frequency counter: a black window in a black bezel, two screws, drum seams."""
    pn.rrect((x - 14, y - 6, x + w + 14, y + h + 6), 7, fill=(28, 26, 24), outline=(10, 10, 10), width=1.2)
    pn.rrect((x - 12, y - 4, x + w + 12, y - 1), 3, fill=(70, 66, 60))
    pn.rrect((x, y, x + w, y + h), 4, fill=rgba(WIN), outline=(0, 0, 0), width=1.0)
    for k in (0.25, 0.5, 0.75):
        pn.line([(x + w * k, y + 3), (x + w * k, y + h - 3)], (44, 42, 40), 1.0)
    pn.rrect((x + 2, y + 2, x + w - 2, y + 7), 3, fill=(0, 0, 0, 140))
    pn.rrect((x + 2, y + h - 6, x + w - 2, y + h - 2), 3, fill=(0, 0, 0, 140))
    screw(pn, x - 7, y + h / 2, 4.2, 70)
    screw(pn, x + w + 7, y + h / 2, 4.2, 10)


# ------------------------------------------------------------------------------------------------------------------
# Assets (film strips and buttons)
# ------------------------------------------------------------------------------------------------------------------
def spun_cap(S, r, cx, cy, rng):
    """Spun aluminium: concentric fine rings plus two broad sheens (the light does not turn with the knob)."""
    yy, xx = np.mgrid[0:S, 0:S].astype(np.float32)
    dx, dy = xx - cx, yy - cy
    rad = np.sqrt(dx * dx + dy * dy)
    th = np.arctan2(dy, dx)
    rings = np.interp(rad, np.arange(0, S), rng.normal(0, 1, S).astype(np.float32))
    sheen = np.cos(2 * (th - math.radians(-50))) ** 2 * 34 + np.cos(th - math.radians(-120)) * 10
    v = 170 + sheen + rings * 7 - (rad / r) ** 3 * 14
    v = np.clip(v, 0, 255)
    img = np.stack([v, v + 1.5, v + 4, np.where(rad <= r, 255, 0)], axis=-1)
    return Image.fromarray(np.uint8(np.clip(img, 0, 255)))


def knob_strip(size=KS, frames=127, sweep=300.0, start=120.0):
    """Black knurled skirt, spun-aluminium cap, a white index on the skirt and a black line on the cap."""
    S = size * SS
    c = S / 2
    rng = np.random.default_rng(5)
    R = c - 4.5 * SS                       # skirt radius
    rc = R * 0.62                          # cap radius
    base = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    sh = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(sh).ellipse([c - R + 1.5 * SS, c - R + 3.5 * SS, c + R + 1.5 * SS, c + R + 3.5 * SS], fill=(0, 0, 0, 150))
    base.alpha_composite(sh.filter(ImageFilter.GaussianBlur(3.2 * SS)))
    d = ImageDraw.Draw(base)
    d.ellipse([c - R, c - R, c + R, c + R], fill=(16, 16, 17, 255))
    for k in range(48):                    # knurling on the skirt's edge
        a = 2 * math.pi * k / 48
        a2 = a + 2 * math.pi / 96
        pts_ = [(c + math.cos(a) * R * 0.80, c + math.sin(a) * R * 0.80), (c + math.cos(a) * (R - SS), c + math.sin(a) * (R - SS)),
                (c + math.cos(a2) * (R - SS), c + math.sin(a2) * (R - SS)), (c + math.cos(a2) * R * 0.80, c + math.sin(a2) * R * 0.80)]
        d.polygon(pts_, fill=(40, 40, 42, 255))
    d.ellipse([c - R * 0.80, c - R * 0.80, c + R * 0.80, c + R * 0.80], fill=(24, 24, 26, 255))
    hl = Image.new("L", (S, S), 0)
    ImageDraw.Draw(hl).arc([c - R + SS, c - R + SS, c + R - SS, c + R - SS], 200, 300, fill=120, width=int(1.6 * SS))
    base.alpha_composite(Image.merge("RGBA", (hl.point(lambda v: 255),) * 3 + (hl.filter(ImageFilter.GaussianBlur(SS)),)))
    # the cap
    ring = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(ring).ellipse([c - rc - 1.2 * SS, c - rc - 0.4 * SS, c + rc + 1.2 * SS, c + rc + 2.2 * SS], fill=(0, 0, 0, 170))
    base.alpha_composite(ring.filter(ImageFilter.GaussianBlur(1.2 * SS)))
    cap = spun_cap(S, rc, c, c, rng)
    base.alpha_composite(cap)
    d = ImageDraw.Draw(base)
    d.ellipse([c - rc, c - rc, c + rc, c + rc], outline=(96, 96, 98, 255), width=int(0.8 * SS))
    over(base, lambda dd: dd.arc([c - rc + SS, c - rc + SS, c + rc - SS, c + rc - SS], 190, 290, fill=(250, 250, 250, 200),
                                 width=int(0.9 * SS)))
    strip = Image.new("RGBA", (size, size * frames), (0, 0, 0, 0))
    for f in range(frames):
        t = f / (frames - 1) if frames > 1 else 0.0
        im = base.copy()
        d = ImageDraw.Draw(im)
        a = math.radians(start + sweep * t)
        ca, sa = math.cos(a), math.sin(a)
        d.line([(c + ca * (rc + 1.4 * SS), c + sa * (rc + 1.4 * SS)), (c + ca * (R - 1.6 * SS), c + sa * (R - 1.6 * SS))],
               fill=(242, 240, 232, 255), width=int(2.6 * SS))
        d.line([(c + ca * rc * 0.18, c + sa * rc * 0.18), (c + ca * (rc - 1.2 * SS), c + sa * (rc - 1.2 * SS))],
               fill=(30, 30, 32, 255), width=int(2.2 * SS))
        strip.paste(im.resize((size, size), Image.LANCZOS), (0, f * size))
    return strip


def bat_toggle(up, w=TOG_W, h=TOG_H, scale=1.0):
    """A chrome bat-handle toggle on a hex nut, seen from the front: the lever points up or down. The image may be
    wider than the toggle (row toggles fill a whole cell, so the Q-Link frame stays even)."""
    S = SS
    k = scale
    im = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
    cx, cy = w * S / 2, h * S / 2
    L = 31 * S * k
    sh = Image.new("RGBA", im.size, (0, 0, 0, 0))
    ds = ImageDraw.Draw(sh)
    hexr = 18 * S * k
    hexagon = [(cx + math.cos(math.radians(60 * j)) * hexr, cy + math.sin(math.radians(60 * j)) * hexr) for j in range(6)]
    ds.polygon([(x + 2 * S, y + 3 * S) for x, y in hexagon], fill=(0, 0, 0, 120))
    tip_y = cy - L if up else cy + L
    ds.line([(cx + 4 * S, cy + 4 * S), (cx + 4 * S, tip_y + 5 * S)], fill=(0, 0, 0, 100), width=int(10 * S * k))
    im.alpha_composite(sh.filter(ImageFilter.GaussianBlur(2.4 * S)))
    d = ImageDraw.Draw(im)
    d.polygon(hexagon, fill=(176, 176, 174, 255), outline=(88, 86, 84, 255))
    inner = [(cx + math.cos(math.radians(60 * j)) * hexr * 0.82, cy + math.sin(math.radians(60 * j)) * hexr * 0.82) for j in range(6)]
    d.polygon(inner, fill=(204, 204, 202, 255))
    d.polygon([inner[3], inner[4], inner[5], (cx, cy)], fill=(232, 232, 230, 255))
    d.polygon([inner[0], inner[1], inner[2], (cx, cy)], fill=(184, 184, 182, 255))
    rb = 10.5 * S * k
    d.ellipse([cx - rb, cy - rb, cx + rb, cy + rb], fill=(140, 140, 140, 255), outline=(66, 66, 66, 255), width=S)
    for j in range(5):                     # thread
        rr = (9.5 - j * 1.5) * S * k
        d.ellipse([cx - rr, cy - rr, cx + rr, cy + rr], outline=(108 + j * 20,) * 3 + (255,), width=max(1, int(0.6 * S)))
    # the bat: tapered, chrome (bright left flank, dark right flank), with a ball end
    sgn = -1 if up else 1
    n = 28
    left, right = [], []
    for i in range(n + 1):
        u = i / n
        y = cy + sgn * u * L
        half = (3.0 + 2.8 * u) * S * k
        left.append((cx - half, y))
        right.append((cx + half, y))
    d.polygon(left + right[::-1], fill=(150, 152, 156, 255), outline=(70, 72, 76, 255))
    for i in range(n):
        u = i / n
        y0 = cy + sgn * u * L
        y1 = cy + sgn * (u + 1 / n) * L
        half = (3.0 + 2.8 * u) * S * k
        d.rectangle([cx - half * 0.6, min(y0, y1), cx - half * 0.05, max(y0, y1)], fill=(238, 240, 242, 255))
        d.rectangle([cx + half * 0.45, min(y0, y1), cx + half * 0.85, max(y0, y1)], fill=(104, 106, 110, 255))
    ty = cy + sgn * L
    rbl = 6.8 * S * k
    d.ellipse([cx - rbl, ty - rbl, cx + rbl, ty + rbl], fill=(180, 182, 186, 255), outline=(86, 88, 92, 255), width=S)
    d.ellipse([cx - rbl * 0.7, ty - rbl * 0.75, cx - rbl * 0.05, ty - rbl * 0.15], fill=(252, 252, 252, 255))
    return im.resize((w, h), Image.LANCZOS)


def push_button(on, size=PUSH):
    """A latching push button: black cap in a chrome hex bezel; when latched it sits lower and its ring glows red."""
    S = size * SS
    c = S / 2
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    sh = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    hexr = S * 0.40
    hexagon = [(c + math.cos(math.radians(30 + 60 * k)) * hexr, c + math.sin(math.radians(30 + 60 * k)) * hexr) for k in range(6)]
    ImageDraw.Draw(sh).polygon([(x + 2 * SS, y + 3 * SS) for x, y in hexagon], fill=(0, 0, 0, 130))
    im.alpha_composite(sh.filter(ImageFilter.GaussianBlur(2.5 * SS)))
    d = ImageDraw.Draw(im)
    d.polygon(hexagon, fill=(180, 180, 178, 255), outline=(86, 84, 82, 255))
    inner = [(c + math.cos(math.radians(30 + 60 * k)) * hexr * 0.84, c + math.sin(math.radians(30 + 60 * k)) * hexr * 0.84) for k in range(6)]
    d.polygon(inner, fill=(210, 210, 208, 255))
    d.polygon([inner[3], inner[4], inner[5], (c, c)], fill=(236, 236, 234, 255))
    rr = S * 0.25
    d.ellipse([c - rr, c - rr, c + rr, c + rr], fill=(60, 60, 60, 255), outline=(30, 30, 30, 255), width=SS)
    if on:
        glow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
        ImageDraw.Draw(glow).ellipse([c - rr * 1.15, c - rr * 1.15, c + rr * 1.15, c + rr * 1.15], fill=(255, 60, 40, 200))
        im.alpha_composite(glow.filter(ImageFilter.GaussianBlur(3 * SS)))
        d = ImageDraw.Draw(im)
        d.ellipse([c - rr, c - rr, c + rr, c + rr], fill=(226, 50, 36, 255))
    rcap = S * (0.185 if on else 0.20)
    d.ellipse([c - rcap, c - rcap + (SS if on else 0), c + rcap, c + rcap + (SS if on else 0)], fill=(14, 14, 15, 255),
              outline=(0, 0, 0, 255), width=SS)
    hl = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(hl).ellipse([c - rcap * 0.7, c - rcap * 0.8, c + rcap * 0.3, c - rcap * 0.05], fill=(255, 255, 255, 60 if on else 90))
    im.alpha_composite(hl.filter(ImageFilter.GaussianBlur(1.5 * SS)))
    return im.resize((size, size), Image.LANCZOS)


def jewel(on, size=LAMP):
    """The red jewel lamp in a chrome bezel."""
    S = size * SS
    c = S / 2
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    if on:
        glow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
        ImageDraw.Draw(glow).ellipse([c - S * 0.36, c - S * 0.36, c + S * 0.36, c + S * 0.36], fill=(255, 70, 40, 140))
        im.alpha_composite(glow.filter(ImageFilter.GaussianBlur(2.2 * SS)))
        d = ImageDraw.Draw(im)
    rb = S * 0.36
    d.ellipse([c - rb, c - rb, c + rb, c + rb], fill=(170, 170, 168, 255), outline=(80, 78, 76, 255), width=SS)
    d.arc([c - rb + SS, c - rb + SS, c + rb - SS, c + rb - SS], 190, 300, fill=(240, 240, 238, 255), width=int(1.4 * SS))
    rj = S * 0.26
    base = (232, 44, 30) if on else (96, 22, 18)
    for k in range(12):
        a0, a1 = 360 * k / 12, 360 * (k + 1) / 12
        f = 1.0 + (0.18 if k % 2 else -0.12)
        d.pieslice([c - rj, c - rj, c + rj, c + rj], a0, a1, fill=tuple(min(255, int(v * f)) for v in base) + (255,))
    ri = rj * 0.5
    d.ellipse([c - ri, c - ri, c + ri, c + ri], fill=tuple(min(255, int(v * (1.25 if on else 1.1))) for v in base) + (255,))
    over(im, lambda dd: dd.ellipse([c - rj * 0.6, c - rj * 0.7, c - rj * 0.1, c - rj * 0.25], fill=(255, 230, 220, 220 if on else 90)))
    return im.resize((size, size), Image.LANCZOS)


def filmstrip(frames_imgs):
    w, h = frames_imgs[0].size
    out = Image.new("RGBA", (w, h * len(frames_imgs)), (0, 0, 0, 0))
    for k, f in enumerate(frames_imgs):
        out.paste(f, (0, k * h))
    return out


def bezier(p0, p1, p2, p3, n=90):
    out = []
    for i in range(n + 1):
        t = i / n
        a, b, c, d = (1 - t) ** 3, 3 * (1 - t) ** 2 * t, 3 * (1 - t) * t ** 2, t ** 3
        out.append((a * p0[0] + b * p1[0] + c * p2[0] + d * p3[0], a * p0[1] + b * p1[1] + c * p2[1] + d * p3[1]))
    return out


CORD = (196, 36, 28)


def patch_cord_strip():
    """One frame per Line (A, B, C, D, Out): a red switchboard cord from the IN jack to that line's jack, both plugs
    seated, and the line's lamp lit. Everything else of the jackfield is in the background."""
    x, y, w, h = PATCH_STRIP
    S = SS
    sx, sy = JACK_X[0] - x, JY2 - y
    frames = []
    for f in range(5):
        tx, ty = JACK_X[f] - x, JY1 - y
        im = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
        # the lit line lamp
        lx, ly = tx * S, (LAMP_Y - y) * S
        g = Image.new("RGBA", im.size, (0, 0, 0, 0))
        ImageDraw.Draw(g).ellipse([lx - 17 * S, ly - 17 * S, lx + 17 * S, ly + 17 * S], fill=(255, 160, 40, 120))
        im.alpha_composite(g.filter(ImageFilter.GaussianBlur(4 * S)))
        d = ImageDraw.Draw(im)
        d.ellipse([lx - 7.2 * S, ly - 7.2 * S, lx + 7.2 * S, ly + 7.2 * S], fill=(255, 182, 58, 255))
        d.ellipse([lx - 4 * S, ly - 4 * S, lx + 4 * S, ly + 4 * S], fill=(255, 226, 150, 255))
        over(im, lambda dd: dd.ellipse([lx - 4.6 * S, ly - 5.4 * S, lx - 0.8 * S, ly - 2.2 * S], fill=(255, 250, 235, 220)))
        # the cord hangs below both jacks (to A, the jack straight above IN, it loops out to the right)
        low = h - 4
        if f == 0:
            ctrl = [(sx, sy), (sx + 30, low + 10), (tx + 92, low - 10), (tx, ty)]
        else:
            # leaning back towards IN, so it crosses the lower designation strip between two legends
            ctrl = [(sx, sy), (sx + (tx - sx) * 0.10, low + 6), (tx - min(58, 18 + 0.3 * (tx - sx)) - (tx - sx) * 0.06, low - 14), (tx, ty)]
        pts_ = [(px * S, py * S) for px, py in bezier(*ctrl)]
        # plugs: black shells seated in the jacks (a thin nickel ring of the jack shows round them)
        for px, py in (ctrl[0], ctrl[3]):
            cx, cy = px * S, py * S
            sh = Image.new("RGBA", im.size, (0, 0, 0, 0))
            ImageDraw.Draw(sh).ellipse([cx - 11 * S + 2 * S, cy - 11 * S + 4 * S, cx + 11 * S + 2 * S, cy + 11 * S + 4 * S],
                                       fill=(0, 0, 0, 150))
            im.alpha_composite(sh.filter(ImageFilter.GaussianBlur(2.2 * S)))
            d = ImageDraw.Draw(im)
            d.ellipse([cx - 11.2 * S, cy - 11.2 * S, cx + 11.2 * S, cy + 11.2 * S], fill=(22, 21, 20, 255), outline=(4, 4, 4, 255), width=S)
            for k in range(20):                # knurled grip
                a = 2 * math.pi * k / 20
                d.line([(cx + math.cos(a) * 8.6 * S, cy + math.sin(a) * 8.6 * S), (cx + math.cos(a) * 10.6 * S, cy + math.sin(a) * 10.6 * S)],
                       fill=(48, 46, 44, 255), width=int(0.9 * S))
            over(im, lambda dd: dd.arc([cx - 10 * S, cy - 10 * S, cx + 10 * S, cy + 10 * S], 195, 290, fill=(200, 198, 192, 150),
                                       width=int(1.3 * S)))
            d = ImageDraw.Draw(im)
            d.ellipse([cx - 8 * S, cy - 8 * S, cx + 8 * S, cy + 8 * S], fill=(120, 22, 16, 255))
        # the cord: shadow on the panel, dark edge, red body, a soft highlight
        sh = Image.new("RGBA", im.size, (0, 0, 0, 0))
        ImageDraw.Draw(sh).line([(px + 4 * S, py + 7 * S) for px, py in pts_], fill=(0, 0, 0, 120), width=int(7 * S), joint="curve")
        im.alpha_composite(sh.filter(ImageFilter.GaussianBlur(3 * S)))
        d = ImageDraw.Draw(im)
        d.line(pts_, fill=mix(CORD, (0, 0, 0), 0.55) + (255,), width=int(8.2 * S), joint="curve")
        d.line(pts_, fill=CORD + (255,), width=int(6.4 * S), joint="curve")
        over(im, lambda dd: dd.line([(px - 1.2 * S, py - 1.8 * S) for px, py in pts_], fill=(255, 150, 128, 150),
                                    width=int(1.6 * S), joint="curve"))
        # strain-relief boots where the cord leaves each plug
        d = ImageDraw.Draw(im)
        for px, py in (ctrl[0], ctrl[3]):
            cx, cy = px * S, py * S
            d.ellipse([cx - 5.8 * S, cy - 5.8 * S, cx + 5.8 * S, cy + 5.8 * S], fill=CORD + (255,),
                      outline=mix(CORD, (0, 0, 0), 0.55) + (255,), width=S)
            over(im, lambda dd: dd.ellipse([cx - 3.6 * S, cy - 4 * S, cx - 0.6 * S, cy - 1.4 * S], fill=(255, 190, 170, 170)))
        frames.append(im.resize((w, h), Image.LANCZOS))
    return filmstrip(frames)


def wave_points(kind, w, h, n=240):
    pts_ = []
    rng = np.random.default_rng(3)
    sh_vals = rng.uniform(-0.85, 0.85, 8)
    drift = np.cumsum(rng.normal(0, 0.06, n + 1))
    drift = (drift - drift.mean()) / (np.abs(drift - drift.mean()).max() + 1e-6) * 0.8
    for i in range(n + 1):
        u = i / n
        ph = (u * 2.0) % 1.0
        if kind == 0:
            v = math.sin(2 * math.pi * ph)
        elif kind == 1:
            v = 1 - 4 * abs(ph - 0.5) if True else 0
            v = -v
        elif kind == 2:
            v = 2 * ph - 1
        elif kind == 3:
            v = 1 - 2 * ph
        elif kind == 4:
            v = 0.85 if ph < 0.5 else -0.85
        elif kind == 5:
            v = sh_vals[int(u * 8) % 8]
        else:
            v = drift[i]
        pts_.append((w * 0.08 + u * w * 0.84, h / 2 - v * h * 0.34))
    return pts_


def wave_window_strip():
    """The black window with the Trip waveform in amber, one frame per wave (Sine, Triangle, Saw Up, Saw Down, Square,
    S&H, Drift)."""
    x, y, w, h = WAVE_WIN
    frames = []
    for k in range(7):
        S = SS
        im = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        d.rounded_rectangle([0, 0, w * S - 1, h * S - 1], radius=8 * S, fill=(14, 13, 12, 255), outline=(0, 0, 0, 255), width=S)
        for gx in range(1, 8):
            d.line([(w * S * gx / 8, 6 * S), (w * S * gx / 8, (h - 6) * S)], fill=(34, 32, 30, 255), width=S)
        d.line([(6 * S, h * S / 2), ((w - 6) * S, h * S / 2)], fill=(46, 43, 40, 255), width=S)
        pts_ = [(px * S, py * S) for px, py in wave_points(k, w, h)]
        glow = Image.new("RGBA", im.size, (0, 0, 0, 0))
        ImageDraw.Draw(glow).line(pts_, fill=(255, 150, 40, 170), width=int(7 * S), joint="curve")
        im.alpha_composite(glow.filter(ImageFilter.GaussianBlur(4 * S)))
        d = ImageDraw.Draw(im)
        d.line(pts_, fill=AMBER + (255,), width=int(3.2 * S), joint="curve")
        over(im, lambda dd: dd.rounded_rectangle([2 * S, 2 * S, w * S - 2 * S, 12 * S], radius=6 * S, fill=(255, 255, 255, 10)))
        frames.append(im.resize((w, h), Image.LANCZOS))
    return filmstrip(frames)


def len_lamps_strip():
    """Eight small lamps under the steps: lamp k is lit while the sequence is at least k + 1 steps long."""
    x, y, w, h = LEN_STRIP
    frames = []
    for f in range(8):
        S = SS
        im = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
        for k in range(8):
            cx = (STEP_X[k] - x) * S
            cy = h * S / 2
            lit = k <= f
            r = 7 * S
            if lit:
                g = Image.new("RGBA", im.size, (0, 0, 0, 0))
                ImageDraw.Draw(g).ellipse([cx - r * 2.0, cy - r * 2.0, cx + r * 2.0, cy + r * 2.0], fill=(255, 150, 30, 120))
                im.alpha_composite(g.filter(ImageFilter.GaussianBlur(3 * S)))
            d = ImageDraw.Draw(im)
            d.ellipse([cx - r - 2 * S, cy - r - 2 * S, cx + r + 2 * S, cy + r + 2 * S], fill=(40, 30, 16, 255))
            d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(255, 176, 50, 255) if lit else (92, 62, 22, 255))
            over(im, lambda dd: dd.ellipse([cx - r * 0.55, cy - r * 0.65, cx - r * 0.05, cy - r * 0.2],
                                           fill=(255, 240, 210, 230 if lit else 70)))
        frames.append(im.resize((w, h), Image.LANCZOS))
    return filmstrip(frames)


def legend_button(text, on, w, h):
    S = SS
    im = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    if on:
        d.rounded_rectangle([1 * S, 2 * S, w * S - 1 * S, h * S - 2 * S], radius=6 * S, fill=(255, 176, 50, 255))
    f = font(FONT_SEMI, 21 * S if len(text) < 3 else 18 * S)
    d.text((w * S / 2, h * S / 2 + 0.5 * S), text, font=f, fill=(24, 18, 10, 255) if on else (226, 220, 206, 255), anchor="mm")
    return im.resize((w, h), Image.LANCZOS)


def line_plate():
    """The black LINE SELECTOR plate (static image child, so the Q-Link frame can enclose it evenly)."""
    x, y, w, h = LINE_PLATE
    S = SS
    im = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
    sh = Image.new("RGBA", im.size, (0, 0, 0, 0))
    ImageDraw.Draw(sh).rounded_rectangle([3 * S, 4 * S, w * S - 2 * S, h * S - 1 * S], radius=16 * S, fill=(0, 0, 0, 90))
    im.alpha_composite(sh.filter(ImageFilter.GaussianBlur(2 * S)))
    d = ImageDraw.Draw(im)
    d.rounded_rectangle([0, 0, w * S - 4 * S, h * S - 4 * S], radius=16 * S, fill=(26, 24, 22, 255), outline=(8, 8, 8, 255), width=S)
    over(im, lambda dd: dd.rounded_rectangle([3 * S, 2 * S, w * S - 7 * S, 6 * S], radius=3 * S, fill=(255, 255, 255, 16)))
    f = font(FONT_SEMI, 14 * S)
    t = "LINE SELECTOR"
    tw = sum(d.textlength(ch, font=f) for ch in t) + 2.2 * S * (len(t) - 1)
    tx = (LINE_KNOB_C[0] - x) * S - tw / 2
    for ch in t:
        d.text((tx, (h - 17) * S), ch, font=f, fill=(232, 226, 210, 255), anchor="lm")
        tx += d.textlength(ch, font=f) + 2.2 * S
    cx, cy = (LINE_KNOB_C[0] - x) * S, (LINE_KNOB_C[1] - y) * S
    for k in range(5):                      # a dot at each position, between the skirt and its legend
        a = math.radians(LINE_ANG[k])
        dx, dy = cx + math.cos(a) * 43.5 * S, cy + math.sin(a) * 43.5 * S
        d.ellipse([dx - 1.9 * S, dy - 1.9 * S, dx + 1.9 * S, dy + 1.9 * S], fill=(232, 226, 210, 255))
    for sx, sy in ((12, 12), (w - 16, 12), (12, h - 16), (w - 16, h - 16)):
        d.ellipse([(sx - 4) * S, (sy - 4) * S, (sx + 4) * S, (sy + 4) * S], fill=(120, 118, 114, 255))
        d.line([((sx - 3) * S, sy * S), ((sx + 3) * S, sy * S)], fill=(40, 40, 40, 255), width=S)
    return im.resize((w, h), Image.LANCZOS)


# ------------------------------------------------------------------------------------------------------------------
# Backgrounds
# ------------------------------------------------------------------------------------------------------------------
def panel_base(dark=False, seed=1):
    top, bot = (TRIP_BG_TOP, TRIP_BG_BOT) if dark else (MUSTARD_TOP, MUSTARD_BOT)
    img = lacquer(W, HT, top, bot, seed, grain=0.9 if dark else 1.0, mottle=0.35, vign=0.10 if dark else 0.06)
    pn = Pane(img)
    # the rack ears: the faceplate's ends, a shade darker past a folded seam, each with two slotted mounting holes
    # and their rack screws
    for ex0 in (0, W - EAR):
        pn.rrect((ex0, 0, ex0 + EAR, HT), 0, fill=(0, 0, 0, 52 if dark else 30))
    for sx_, lit in ((EAR, EAR + 1.3), (W - EAR, W - EAR - 1.3)):
        pn.line([(sx_, 2), (sx_, HT - 2)], (0, 0, 0, 120), 1.4)
        pn.line([(lit, 2), (lit, HT - 2)], (255, 255, 255, 26 if dark else 54), 1.0)
    for ex in (EAR / 2, W - EAR / 2):
        for sy in (46, HT - 46):
            pn.rrect((ex - 5, sy - 17, ex + 5, sy + 17), 5, fill=(8, 7, 6, 235))
            pn.rrect((ex - 5, sy - 17, ex + 5, sy - 15), 1, fill=(255, 255, 255, 30))
            screw(pn, ex, sy + 4, 6.0, 40 + int(ex + sy) % 60)
    pn.rrect((1, 1, W - 1, HT - 1), 5, outline=(0, 0, 0, 150), width=2)
    pn.rrect((3, 3, W - 3, HT - 3), 4, outline=(255, 255, 255, 30 if dark else 60), width=1)
    return img


def print_col(dark):
    return CREAM if dark else PRINT


def draw_knob_cell(pn, wd, dark):
    cx, top = wd["cx"], wd["top"]
    col = print_col(dark)
    pn.text((cx, top + NAME_DY), wd["name"], 19, rgba(col), track=1.4)
    kcx, kcy = cx, top + KNOB_DY + KS / 2
    p = wd["param"]
    if p in BIPOLAR:
        ticks_around(pn, kcx, kcy, KS / 2 + 1, KS / 2 + 6, rgba(col), n=11, major=(0, 5, 10))
    elif p in CHOICES:
        n = len(CHOICES[p])
        ticks_around(pn, kcx, kcy, KS / 2 + 1, KS / 2 + 6, rgba(col), n=n if n <= 8 else 2, major=(0, n - 1))
    else:
        ticks_around(pn, kcx, kcy, KS / 2 + 1, KS / 2 + 6, rgba(col), n=11, major=(0, 10))
    if wd["readout"] == "counter":
        counter_window(pn, cx - 58, top + VAL_DY - 2, 116, VAL_H + 4)
    elif wd["readout"] == "window":
        readout_window(pn, cx - VAL_W / 2, top + VAL_DY, VAL_W, VAL_H, dark)


def draw_tog_cell(pn, wd, dark):
    cx, top = wd["cx"], wd["top"]
    col = print_col(dark)
    pn.text((cx, top + NAME_DY), wd["name"], 17 if len(wd["name"]) > 8 else 19, rgba(col), track=1.2)
    pn.text((cx, top + 32), wd["up"], 15, rgba(col), track=1.0)
    pn.text((cx, top + 140), wd["down"], 15, rgba(col), track=1.0)


def draw_widgets_art(base, widgets, dark):
    pn = Pane(base)
    for wd in widgets:
        if wd["kind"] == "knob":
            draw_knob_cell(pn, wd, dark)
        elif wd["kind"] == "tog":
            draw_tog_cell(pn, wd, dark)
        elif wd["kind"] == "push":
            pn.text((wd["cx"], wd["cy"] - 70), wd["name"], 18, rgba(print_col(dark)), track=1.4)
        elif wd["kind"] == "step":
            k = wd["n"]
            pn.text((wd["cx"], wd["top"] + 52), str(k + 1), 32, rgba(RED if k == 0 else PRINT))


def find(widgets, *params):
    out = []
    for p in params:
        out += [w for w in widgets if w.get("param") == p and w["kind"] in ("knob", "tog", "sel")]
    return out


def frames_for(ws, sections_by_row, colour):
    """Draws each Q-Link row's frame (= its Q-Link rectangle) with its section headings."""
    rects = qrects(ws)
    rows = sorted({w["row"] for w in ws if w.get("row") is not None})
    return [(r, rect, sections_by_row[r]) for r, rect in zip(rows, rects)]


def draw_frames(img, ws, sections_by_row, colour):
    for _r, rect, secs in frames_for(ws, sections_by_row, colour):
        row_frame(img, rect, secs, colour)


def draw_line_tab():
    ws = line_widgets()
    img = panel_base(seed=11)
    a, b = col_span(0, 3)
    p0 = LINE_PLATE[0]
    draw_frames(img, ws, {0: [("FEEDBACK LOOP", a, b)],
                          1: [("", p0, p0 + LINE_PLATE[2]), ("LINE FILTERS",) + col_span(1, 3)],
                          2: [("LEVELS", a, b)]}, PRINT)
    draw_widgets_art(img, ws, False)
    draw_patch(img)
    draw_name_plate(img, (BAY_X0 + 20, 330, BAY_X1 - 16, 612))
    return img, ws


def draw_patch(img):
    """The LINE PATCH jackfield: a black panel with line lamps, two designation strips and two rows of jacks. The
    cord, the seated plugs and the lit lamp are the patch_cord strip on top."""
    x, y, w, h = PATCH
    sh = Image.new("RGBA", img.size, (0, 0, 0, 0))
    Pane(sh).rrect((x + 3, y + 5, x + w + 3, y + h + 5), 10, fill=(0, 0, 0, 120))
    img.alpha_composite(sh.filter(ImageFilter.GaussianBlur(BGS * 4)))
    panel = lacquer(w, h, (34, 33, 31), (22, 21, 20), 21, grain=1.8, mottle=0.5, vign=0.08)
    m = Image.new("L", panel.size, 0)
    ImageDraw.Draw(m).rounded_rectangle([0, 0, panel.width - 1, panel.height - 1], radius=10 * BGS, fill=255)
    img.paste(panel, (x * BGS, y * BGS), m)
    pn = Pane(img)
    pn.rrect((x, y, x + w, y + h), 10, outline=(0, 0, 0), width=1.5)
    pn.rrect((x + 4, y + 2, x + w - 4, y + 5), 3, fill=(255, 255, 255, 22))
    for sx_, sy_ in ((x + 13, y + 13), (x + w - 13, y + 13), (x + 13, y + h - 13), (x + w - 13, y + h - 13)):
        screw(pn, sx_, sy_, 5.5, 20 + sx_ % 70)
    # line lamps (the lit one is in the strip)
    for k in range(5):
        lx = JACK_X[k]
        pn.ellipse(lx + 0.6, LAMP_Y + 1.4, 10.5, fill=(0, 0, 0, 120))
        pn.ellipse(lx, LAMP_Y, 10, fill=(150, 150, 146), outline=(46, 44, 42), width=1.0)
        pn.arc((lx - 9, LAMP_Y - 9, lx + 9, LAMP_Y + 9), 190, 300, (230, 230, 226), 1.4)
        pn.ellipse(lx, LAMP_Y, 7.2, fill=(84, 56, 22))
        pn.ellipse(lx - 2, LAMP_Y - 2.6, 2.2, fill=(255, 226, 180, 70))
    # designation strips: typed cream card under a clear cover, in a metal holder
    x0, x1 = JACK_X[0] - 33, JACK_X[-1] + 33
    for (y0, y1), labels, reds in ((DESIG1, ("A", "B", "C", "D", "OUT"), ()), (DESIG2, ("IN", "MON", "TONE", "LOOP", "GND"), (0,))):
        pn.rrect((x0 - 2.5, y0 - 2.5, x1 + 2.5, y1 + 2.5), 3, fill=(96, 94, 90), outline=(10, 10, 10), width=1.0)
        pn.rrect((x0, y0, x1, y1), 2, fill=CREAM)
        for k in range(1, 5):
            xm = (JACK_X[k - 1] + JACK_X[k]) / 2
            pn.line([(xm, y0 + 3), (xm, y1 - 3)], rgba(CREAM_SOFT), 1.0)
        for k, t in enumerate(labels):
            pn.text((JACK_X[k], (y0 + y1) / 2 + 0.5), t, 15, rgba(RED if k in reds else PRINT), track=1.4)
        pn.rrect((x0 + 1, y0 + 1, x1 - 1, y0 + 6), 2, fill=(255, 255, 255, 70))
    # the jacks: nickel bushings with black throats
    for jy in (JY1, JY2):
        for k in range(5):
            cx = JACK_X[k]
            pn.ellipse(cx + 0.8, jy + 1.8, 15, fill=(0, 0, 0, 120))
            pn.ellipse(cx, jy, 14, fill=(150, 150, 146), outline=(56, 54, 52), width=1.2)
            pn.arc((cx - 12.4, jy - 12.4, cx + 12.4, jy + 12.4), 190, 300, (238, 238, 234), 2.0)
            pn.arc((cx - 12.4, jy - 12.4, cx + 12.4, jy + 12.4), 20, 110, (96, 96, 92), 1.6)
            pn.ellipse(cx, jy, 9, fill=(92, 92, 88))
            pn.ellipse(cx, jy, 6.6, fill=(6, 6, 6))
            pn.ellipse(cx - 1.6, jy - 2, 1.5, fill=(64, 64, 64))
    pn.text((x + w / 2, y + h + 18), "LINE PATCH", 17, rgba(PRINT), track=1.6)


def draw_name_plate(img, b):
    """The maker's corner: outlined slanted lettering, the maker's line, binding posts and the POWER jewel."""
    x0, y0, x1, y1 = b
    pn = Pane(img)
    cx = (x0 + x1) / 2
    pn.text((cx, y0 + 16), "TELEPHONE LINE SIMULATOR", 15, rgba(PRINT), track=2.2)
    # "Linez" in outlined, slanted letters (like the set's own lettering)
    f = font(FONT_SEMI, 92 * BGS)
    tmp = Image.new("RGBA", (700 * BGS, 140 * BGS), (0, 0, 0, 0))
    dt = ImageDraw.Draw(tmp)
    dt.text((40 * BGS, 70 * BGS), "Linez", font=f, fill=(0, 0, 0, 0), stroke_width=int(2.6 * BGS),
            stroke_fill=rgba(PRINT), anchor="lm")
    dt.text((40 * BGS, 70 * BGS), "Linez", font=f, fill=rgba(MUSTARD, 0), anchor="lm")
    sh = 0.22
    tmp = tmp.transform(tmp.size, Image.AFFINE, (1, sh, -sh * 70 * BGS, 0, 1, 0), resample=Image.BICUBIC)
    bbox = tmp.getbbox()
    tmp = tmp.crop(bbox)
    img.alpha_composite(tmp, (int(cx * BGS - tmp.width / 2), int((y0 + 34) * BGS)))
    yy = y0 + 34 + tmp.height / BGS + 10
    pn.line([(x0 + 40, yy), (x1 - 40, yy)], rgba(PRINT), 1.4)
    gc_mark(pn, (cx, yy + 18), 17, PRINT)
    pn.text((cx, yy + 38), "CRATE-DUG FILTH • ON THE LINE", 13, rgba(PRINT_SOFT), path=FONT_MED, track=1.6)
    # bottom row: two binding posts and the power jewel
    by = y1 - 40
    for k, (bx, colr, lab) in enumerate(((x0 + 70, (196, 34, 28), "LINE"), (x0 + 150, (24, 22, 20), "GND"))):
        binding_post(img, bx, by, colr)
        pn.text((bx, by + 30), lab, 13, rgba(PRINT), track=1.4)
    jx = x1 - 90
    j = jewel(True, 44).resize((44 * BGS, 44 * BGS), Image.LANCZOS)
    img.alpha_composite(j, (int((jx - 22) * BGS), int((by - 22) * BGS)))
    pn.text((jx, by + 30), "POWER", 13, rgba(PRINT), track=1.4)


def binding_post(img, cx, cy, colr):
    pn = Pane(img)
    sh = Image.new("RGBA", img.size, (0, 0, 0, 0))
    Pane(sh).ellipse(cx + 2, cy + 4, 19, fill=(0, 0, 0, 110))
    img.alpha_composite(sh.filter(ImageFilter.GaussianBlur(BGS * 3)))
    pn = Pane(img)
    pn.ellipse(cx, cy, 19, fill=rgba(mix(colr, (0, 0, 0), 0.35)))
    pn.ellipse(cx, cy, 16, fill=rgba(colr))
    pn.ellipse(cx - 4, cy - 5, 8, fill=rgba(mix(colr, (255, 255, 255), 0.35)))
    pn.ellipse(cx, cy, 6.5, fill=(160, 150, 120), outline=(70, 60, 40), width=1)
    pn.ellipse(cx, cy, 3.2, fill=(30, 26, 20))


def draw_shift_tab():
    ws = shift_widgets()
    img = panel_base(seed=12)
    draw_frames(img, ws, {0: [("PHASE JITTER",) + col_span(0, 1), ("FREQ SHIFT",) + col_span(2, 3)],
                          1: [("2ND \u2013 NONLIN DIST \u2013 3RD",) + col_span(0, 1), ("RANDOM NOISE",) + col_span(2, 3)],
                          2: [("LINE CHARACTER",) + col_span(0, 3)]}, PRINT)
    draw_widgets_art(img, ws, False)
    pn = Pane(img)
    bay_rule(pn)
    draw_serial_plate(img, (BAY_X0 + 40, ROW_TOP[2] + 6, BAY_X1 - 30, ROW_TOP[2] + CH - 2))
    return img, ws


def bay_rule(pn, dark=False):
    col = rgba(CREAM_SOFT if dark else PRINT_SOFT, 150)
    for k in (0, 1):
        y = (ROW_TOP[k] + CH + ROW_TOP[k + 1]) / 2
        pn.line([(BAY_X0 + 26, y), (BAY_X1 - 26, y)], col, 1.2)


def draw_serial_plate(img, b):
    """A small engraved aluminium plate: model, line impedance, serial."""
    x0, y0, x1, y1 = b
    pn = Pane(img)
    sh = Image.new("RGBA", img.size, (0, 0, 0, 0))
    Pane(sh).rrect((x0 + 2, y0 + 3, x1 + 2, y1 + 3), 8, fill=(0, 0, 0, 90))
    img.alpha_composite(sh.filter(ImageFilter.GaussianBlur(BGS * 3)))
    plate = lacquer(int(x1 - x0), int(y1 - y0), (214, 214, 210), (186, 186, 182), 8, grain=2.4, mottle=0.6, vign=0.05)
    m = Image.new("L", plate.size, 0)
    ImageDraw.Draw(m).rounded_rectangle([0, 0, plate.width - 1, plate.height - 1], radius=8 * BGS, fill=255)
    img.paste(plate, (int(x0 * BGS), int(y0 * BGS)), m)
    pn = Pane(img)
    pn.rrect((x0, y0, x1, y1), 8, outline=(110, 110, 106), width=1.2)
    for sx, sy in ((x0 + 14, y0 + 14), (x1 - 14, y0 + 14), (x0 + 14, y1 - 14), (x1 - 14, y1 - 14)):
        screw(pn, sx, sy, 5, 20 + sx % 60)
    cx = (x0 + x1) / 2
    eng = (52, 50, 46)
    gc_mark(pn, (cx, y0 + 30), 19, eng)
    pn.text((cx, y0 + 56), "MODEL LZ-1  •  600 Ω LINE", 15, rgba(eng), path=FONT_MED, track=1.4)
    pn.text((cx, y0 + 78), "TELEPHONE LINE SIMULATOR", 13, rgba(eng), path=FONT_MED, track=1.4)
    pn.text((cx, y0 + 100), "SER. 0110", 13, rgba(eng), path=FONT_MED, track=1.4)


def draw_pulse_tab():
    ws = pulse_widgets()
    img = panel_base(seed=13)
    draw_frames(img, ws, {0: [("PULSE SEQUENCER",) + col_span(0, 3)]}, PRINT)
    r0 = qrects(ws)[0]
    section_box(img, (BAY_X0 + 20, r0[1], BAY_X1 - 18, r0[1] + r0[3]), "PULSES", PRINT)
    section_box(img, (r0[0], r0[1] + r0[3] + 16, BAY_X1 - 18, HT - 16), "STEPS", PRINT)
    draw_widgets_art(img, ws, False)
    pn = Pane(img)
    lx = (r0[0] + STEP_X[0] - STEP_W / 2) / 2 + 2
    ty = STEP_TOP + 74 + STEP_H / 2
    pn.text((lx, ty - 44), "ON", 16, rgba(PRINT), track=1.2)
    pn.line([(lx, ty - 30), (lx, ty + 30)], rgba(PRINT), 1.6)
    for sgn in (-1, 1):
        pn.polygon([(lx - 5, ty + sgn * 22), (lx + 5, ty + sgn * 22), (lx, ty + sgn * 32)], rgba(PRINT))
    pn.text((lx, ty + 44), "OFF", 16, rgba(PRINT), track=1.2)
    pn.text((lx, LEN_STRIP[1] + LEN_STRIP[3] / 2), "LENGTH", 15, rgba(PRINT), track=1.6)
    return img, ws


def draw_trip_tab():
    ws = trip_widgets()
    img = panel_base(dark=True, seed=14)
    draw_frames(img, ws, {0: [("TRIP",) + col_span(0, 3)], 1: [("TRIP DEPTH",) + col_span(0, 3)],
                          2: [("TRIP DEPTH",) + col_span(0, 1), ("RANDOM",) + col_span(2, 2)]}, CREAM)
    draw_widgets_art(img, ws, True)
    pn = Pane(img)
    x, y, w, h = WAVE_WIN
    pn.rrect((x - 6, y - 6, x + w + 6, y + h + 6), 12, fill=(10, 10, 9), outline=(0, 0, 0), width=1.2)
    pn.text((x + w / 2, y + h + 24), "WAVE", 15, rgba(CREAM_SOFT), track=2.4)
    r2 = qrects(ws)[2]
    section_box(img, (HITS_BOX[0], r2[1], HITS_BOX[1], r2[1] + r2[3]), "HITS", CREAM)
    pn = Pane(img)
    bx = (BAY_X0 + BAY_X1) / 2
    pn.text((bx, ROW_TOP[1] + 60), "how far the Trip LFO moves each target", 15, rgba(CREAM_SOFT), path=FONT_MED)
    pn.text((bx, ROW_TOP[1] + 86), "\u2212 inverted     0 off     + in phase", 15, rgba(CREAM_SOFT), path=FONT_MED)
    return img, ws


# ------------------------------------------------------------------------------------------------------------------
# TUI.json and Q-Links.json
# ------------------------------------------------------------------------------------------------------------------
FONT_NAME = "Titillium Web"


def label(kind, colour, height, just="horizontallyCentred verticallyCentred", style="SemiBold", handle="Data"):
    pairs = [("version", 1),
             ("textStyle", obj(("version", 1),
                               ("font", obj(("version", 1), ("name", FONT_NAME), ("style", style), ("height", float(height)))),
                               ("colour", colour), ("justification", just), ("case", "Original"))),
             ("type", kind), ("handleName", handle)]
    return Obj(pairs)


def focus_child(w, h):
    return entry("focus", "Focus", obj(("version", 1), ("backgroundColour", "18ffffff"), ("outlineColour", "ffffb030"),
                                       ("backgroundInset", 2.0), ("outlineThickness", 1.0)),
                 "0 0 %d %d" % (w, h), "No", "Show", "WhenFocussed")


def acts(overlay):
    return [action("Mouse Down", "Q-Link", "Data", ""), action("Double Click", "Show Overlay", "Data", overlay),
            action("Enter Pressed", "Show Overlay", "Data", overlay)]


def knob_cell_def(readout, bipolar):
    kx = (CW - KS) // 2
    children = [focus_child(CW, CH),
                entry("knob", "Knob", knob_filmstrip_data("knob.png", 127), "%d %d %d %d" % (kx, KNOB_DY, KS, KS),
                      "No", "Show", "Always")]
    if readout == "counter":
        children.append(entry("value", "Label", label("Value", argb(VALUE_TEXT), 23.0),
                              "%d %d %d %d" % ((CW - 116) // 2, VAL_DY - 2, 116, VAL_H + 4), "No", "Show", "Always"))
    elif readout == "window":
        children.append(entry("value", "Label", label("Value", argb(VALUE_TEXT), 20.0),
                              "%d %d %d %d" % ((CW - VAL_W) // 2, VAL_DY, VAL_W, VAL_H), "No", "Show", "Always"))
    return component_definition(acts("knob overlay bi" if bipolar else "knob overlay"), children, "00000000")


def sel_def():
    children = [focus_child(KS, KS),
                entry("knob", "Knob", knob_filmstrip_data("sel_line.png", 5), "0 0 %d %d" % (KS, KS), "No", "Show", "Always")]
    return component_definition(acts("knob overlay"), children, "00000000")


def cell_name(wd):
    return "cell_%s%s" % (wd["readout"], "_bi" if wd["param"] in BIPOLAR else "")


def children_for(widgets):
    ch = []
    for wd in widgets:
        k = wd["kind"]
        p = wd.get("param")
        remap = [("Data", H(p))] if p else []
        b = "%d %d %d %d" % bounds_of(wd)
        if k == "knob":
            ch.append(entry(p, cell_name(wd), obj(("version", 1), ("handleName", "Data")), b, "Yes", "Hide", "Always", remap=remap))
        elif k == "sel":
            ch.append(entry(p, "cell_sel", obj(("version", 1), ("handleName", "Data")), b, "Yes", "Hide", "Always", remap=remap))
        elif k == "tog":
            on, off = ("togw_up.png", "togw_down.png") if wd.get("wide") else ("tog_up.png", "tog_down.png")
            ch.append(entry(p, "Button", button_data(on, off, 1, 1), b, "No", "Hide", "Always", remap=remap))
        elif k == "step":
            ch.append(entry(p, "Button", button_data("step_up.png", "step_down.png", 1, 1), b, "No", "Hide", "Always", remap=remap))
        elif k == "push":
            ch.append(entry(p, "Button", button_data("push_on.png", "push_off.png", 1, 1), b, "No", "Hide", "Always", remap=remap))
        elif k == "radio":
            ch.append(entry("%s %d" % (p, wd["idx"]), "Button", button_data(wd["img"] + "_on.png", wd["img"] + "_off.png", wd["idx"], wd["n"]),
                            b, "No", "Hide", "Always", remap=remap))
        elif k == "lamp":
            strip = obj(("version", 2), ("imageType", "FilmStrip"), ("colour", "0"), ("image", "lamp.png"), ("numFrames", 2),
                        ("handleName", "Data"))
            ch.append(entry(p + " lamp", "Image", strip, b, "No", "Hide", "Always", remap=remap))
        elif k == "strip":
            strip = obj(("version", 2), ("imageType", "FilmStrip"), ("colour", "0"), ("image", wd["img"]),
                        ("numFrames", wd["frames"]), ("handleName", "Data"))
            ch.append(entry(p + " " + wd["img"].split(".")[0], "Image", strip, b, "No", "Hide", "Always", remap=remap))
        elif k == "plate":
            img = obj(("version", 2), ("imageType", "Regular"), ("colour", "0"), ("image", wd["img"]))
            ch.append(entry(wd["img"].split(".")[0], "Image", img, b, "No", "Show", "Always"))
    return ch


TABS = ["LINE", "SHIFT", "PULSE", "TRIP", "BENT"]


def build_tui(pages):
    defs = []
    for readout in ("window", "counter"):
        for bi in (False, True):
            defs.append(("cell_%s%s" % (readout, "_bi" if bi else ""), knob_cell_def(readout, bi)))
    defs.append(("cell_sel", sel_def()))
    bgc = "ff1a1612"
    defs.append(("knob overlay", overlay_component("KnobOverlay", knob_overlay_data(False), bgc)))
    defs.append(("knob overlay bi", overlay_component("KnobOverlay", knob_overlay_data(True), bgc)))
    tabs = []
    for fk, name in enumerate(TABS[:4]):
        widgets = pages[name]
        rects = ["%d %d %d %d" % r for r in qrects(widgets)]
        tabs.append(obj(("version", 1), ("tabName", name), ("fnKeyIndex", fk), ("fnKeySubIndex", 0),
                        ("componentDefinition", component_definition([], children_for(widgets), "ff1a1612",
                                                                     bg_image="bg_%s.png" % name.lower())),
                        ("qlinkBoundsData", rects)))
    bdefs, bchildren, brects = bent_board.tui_page(bent_spec.SPEC, H)
    defs.extend(bdefs.items())
    tabs.append(obj(("version", 1), ("tabName", "BENT"), ("fnKeyIndex", 4), ("fnKeySubIndex", 0),
                    ("componentDefinition", component_definition([], bchildren, "ff1a1612", bg_image="bg_bent.png")),
                    ("qlinkBoundsData", brects)))
    replacements = [obj(("key", H(n)), ("value", list(c))) for n, c in CHOICES.items()]
    replacements += [obj(("key", H(n)), ("value", ["Off", "On"])) for n in BOOLS]
    page = obj(("version", 1),
               ("componentDefinitions", obj(("version", 2), ("importFiles", []),
                                            ("localComponentDefinitions", [obj(("key", k), ("value", v)) for k, v in defs]))),
               ("replacementStrings", replacements),
               ("info", obj(("version", 1), ("type", "CompleteDescription"))),
               ("tabs", tabs))
    return obj(("pageData", page))


QROWS = {
    "LINE": [["Feedback", "FB LP", "Loop Delay", "Loop Div"], ["Line", "Width", "HP Q", "LP Q"],
             ["Input", "Mix", "Output", "Limiter"]],
    "SHIFT": [["Jitter Deg", "Jitter Hz", "Shift Hz", "Leakage"], ["2nd Dist", "3rd Dist", "Noise", "Hum"],
              ["Stereo", "Codec", "Diode Drift", "Oversample"]],
    "PULSE": [["Pulse Rate", "Pulse Div", "Pulse Len", "Pulse Vol"]],
    "TRIP": [["Trip Speed", "Trip Div", "Trip Wave", "Trip"], ["Mod Jitter", "Mod Shift", "Mod 2nd", "Mod 3rd"],
             ["Mod FB", "Mod Noise", "Auto Hits"]],
}
PROGRAM_QROWS = [["Feedback", "FB LP", "Shift Hz", "Jitter Deg"], ["Input", "Mix", "Output", "Line"],
                 ["2nd Dist", "3rd Dist", "Noise", "Loop Delay"], ["Trip Speed", "Mod FB", "Leakage", "Hum"]]


def qmap_rows(rows):
    m = {}
    for r, params in enumerate(rows):
        for c, p in enumerate(params):
            m[13 + c - 4 * r] = P[p]
    return Obj(("Q-Link %d" % q, m.get(q, -1)) for q in range(1, 17))


def build_qlinks():
    entries = []
    for t, name in enumerate(TABS[:4]):
        entries.append(obj(("Tab", t + 1), ("SubTab", 1), ("Bank Direction", "RowTopDown"), ("Q-Links", qmap_rows(QROWS[name]))))
    entries.append(obj(("Tab", 5), ("SubTab", 1), ("Bank Direction", "RowTopDown"),
                       ("Q-Links", qmap_rows(bent_board.qlink_rows(bent_spec.SPEC)))))
    return obj(("version", 4), ("info", obj(("version", 1), ("type", "CompleteDescription"))),
               ("Screen Mode Q-Links", obj(("version", 4), ("map", entries))),
               ("Program Mode Q-Links", qmap_rows(PROGRAM_QROWS)))


def check_qrows(pages):
    """The Q-Link map of each tab must be exactly the parameters inside that row's rectangle."""
    for name, rows in QROWS.items():
        ws = pages[name]
        for r, params in enumerate(rows):
            inrow = {w["param"] for w in ws if w.get("row") == r and w["kind"] in ("knob", "tog", "sel")}
            if inrow != set(params):
                sys.exit("make_skin: %s row %d holds %s but its Q-Links are %s" % (name, r + 1, sorted(inrow), params))


# ------------------------------------------------------------------------------------------------------------------
# Previews
# ------------------------------------------------------------------------------------------------------------------
DEMO = {"Output": 0.0, "Input": 6.0, "Mix": 100, "Limiter": 1, "Line": 1, "Width": 50, "HP Q": 0.71, "LP Q": 1.4,
        "Feedback": 72, "FB LP": 3200, "Noise": 12, "Noise Env": 1, "Jitter": 1, "Jitter Deg": 18, "Jitter Hz": 6,
        "Shift": 1, "Shift Dir": 1, "Shift Hz": 1.8, "Leakage": 20, "2nd On": 1, "2nd Dist": 25, "3rd On": 1,
        "3rd Dist": 10, "3rd Pol": 1, "Pulses": 1, "Pulse Trig": 1, "Pulse Rate": 4, "Pulse Div": 4, "Pulse Len": 6,
        "Pulse Vol": 60, "Step 1": 1, "Step 2": 0, "Step 3": 1, "Step 4": 0, "Step 5": 1, "Step 6": 1, "Step 7": 0,
        "Step 8": 1, "Trip": 1, "Trip Wave": 0, "Trip Div": 8, "Trip Speed": 0.5, "Mod Jitter": 25, "Mod Shift": -40,
        "Mod 2nd": 0, "Mod 3rd": 15, "Mod FB": -30, "Mod Noise": 0, "Phase Hit": 0, "Amp Hit": 1, "Drop Out": 0,
        "Diode Drift": 1, "Oversample": 0, "Stereo": 35, "Loop Div": 8, "Loop Delay": 180, "Auto Hits": 15,
        "Codec": 1, "Hum": 8, "Hum Freq": 1}


def norm_of(p, v):
    if p in CHOICES:
        return v / max(1, len(CHOICES[p]) - 1)
    if p in BOOLS:
        return float(v)
    r = RANGES[p]
    lo, hi = r[0], r[1]
    if len(r) > 2 and r[2] == "log":
        return math.log(v / lo) / math.log(hi / lo)
    if len(r) > 2 and r[2] == "skew":
        return ((v - lo) / (hi - lo)) ** r[3]
    return (v - lo) / (hi - lo)


def hz_text(v):
    if v >= 1000:
        return "%.2f kHz" % (v / 1000)
    if v >= 100:
        return "%.0f Hz" % v
    if v >= 10:
        return "%.1f Hz" % v
    return "%.2f Hz" % v


def text_of(p, v):
    if p in CHOICES:
        return CHOICES[p][int(v)]
    if p in ("Output", "Input"):
        return "%.1f dB" % v
    if p in ("HP Q", "LP Q"):
        return "Q %.2f" % v
    if p in ("FB LP", "Jitter Hz", "Shift Hz", "Pulse Rate", "Trip Speed"):
        return hz_text(v)
    if p == "Jitter Deg":
        return "%.1f deg" % v
    if p in BIPOLAR:
        return "0 %" if abs(v) < 0.5 else "%+.0f %%" % v
    if p == "Loop Delay":
        return "%.0f ms" % v if v >= 9.95 else "%.1f ms" % v
    if p == "Pulse Len":
        return "%d" % v
    return "%.0f %%" % v


def frame(img, k, frames):
    hh = img.height // frames
    return img.crop((0, k * hh, img.width, (k + 1) * hh))


def render_preview(bg, widgets, assets, qrect=None):
    im = bg.convert("RGBA").copy()
    d = ImageDraw.Draw(im, "RGBA")
    vf = font(FONT_SEMI, 19)
    cf = font(FONT_SEMI, 22)
    for wd in widgets:
        k = wd["kind"]
        p = wd.get("param")
        x, y, w, h = bounds_of(wd)
        v = DEMO.get(p, 0)
        if k == "knob":
            fi = int(round(norm_of(p, v) * 126))
            im.alpha_composite(frame(assets["knob.png"], fi, 127), (x + (CW - KS) // 2, y + KNOB_DY))
            if wd["readout"] == "counter":
                d.text((wd["cx"], y + VAL_DY + VAL_H / 2), text_of(p, v), font=cf, fill=VALUE_TEXT, anchor="mm")
            else:
                d.text((wd["cx"], y + VAL_DY + VAL_H / 2), text_of(p, v), font=vf, fill=VALUE_TEXT, anchor="mm")
        elif k == "sel":
            im.alpha_composite(frame(assets["sel_line.png"], int(v), 5), (x, y))
        elif k == "tog":
            pre = "togw" if wd.get("wide") else "tog"
            im.alpha_composite(assets[pre + ("_up.png" if v >= 0.5 else "_down.png")], (x, y))
        elif k == "step":
            im.alpha_composite(assets["step_up.png" if v >= 0.5 else "step_down.png"], (x, y))
        elif k == "push":
            im.alpha_composite(assets["push_on.png" if v >= 0.5 else "push_off.png"], (x, y))
        elif k == "radio":
            im.alpha_composite(assets[wd["img"] + ("_on.png" if int(v) == wd["idx"] else "_off.png")], (x, y))
        elif k == "lamp":
            im.alpha_composite(frame(assets["lamp.png"], 1 if v >= 0.5 else 0, 2), (x, y))
        elif k == "strip":
            n = wd["frames"]
            fi = int(round(norm_of(p, v) * (n - 1)))
            im.alpha_composite(frame(assets[wd["img"]], fi, n), (x, y))
        elif k == "plate":
            im.alpha_composite(assets[wd["img"]], (x, y))
    if qrect:
        x, y, w, h = qrect
        d.rounded_rectangle([x, y, x + w, y + h], radius=10, outline=(255, 162, 26, 255), width=3)
    return im


# ------------------------------------------------------------------------------------------------------------------
def check_params(params_json):
    with open(params_json, encoding="utf-8") as f:
        params = json.load(f)["params"]
    names = [p["name"] for p in params]
    if names != PARAMS:
        for i, (a, b) in enumerate(zip(names, PARAMS)):
            if a != b:
                sys.exit('make_skin: parameter %d is "%s", the skin expects "%s"' % (i, a, b))
        sys.exit("make_skin: the plugin has %d parameters, the skin expects %d" % (len(names), len(PARAMS)))
    for p in params:
        if p["name"] in CHOICES and p.get("choices") != CHOICES[p["name"]]:
            sys.exit("make_skin: choices of %s differ: %s" % (p["name"], p.get("choices")))
        if p["name"] in BOOLS and p.get("choices") != ["Off", "On"]:
            sys.exit("make_skin: %s is not a bool any more" % p["name"])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("params")
    ap.add_argument("out")
    ap.add_argument("--preview")
    ap.add_argument("--screenshot", help="also save the LINE page render here (the catalogue screenshot)")
    ap.add_argument("--marker-font", default="sedgwick", help="sedgwick (ships) or a path to a font for mock-ups only")
    a = ap.parse_args()
    if a.marker_font != "sedgwick":
        bent_board.set_marker_font("slopdogz", a.marker_font)
    check_params(a.params)
    pages = {"LINE": line_widgets(), "SHIFT": shift_widgets(), "PULSE": pulse_widgets(), "TRIP": trip_widgets()}
    for name, ws in pages.items():
        check_layout(name, ws)
    check_qrows(pages)
    if os.path.isdir(a.out):
        shutil.rmtree(a.out)
    os.makedirs(a.out)
    assets = {}

    def save(name, im):
        assets[name] = im
        im.save(os.path.join(a.out, name), optimize=True)

    save("knob.png", knob_strip())
    save("sel_line.png", filmstrip([frame(knob_strip(frames=2, sweep=a - 120.0), 1, 2) for a in LINE_ANG]))
    save("tog_up.png", bat_toggle(True))
    save("tog_down.png", bat_toggle(False))
    save("togw_up.png", bat_toggle(True, CW, TOG_H))
    save("togw_down.png", bat_toggle(False, CW, TOG_H))
    save("step_up.png", bat_toggle(True, STEP_W, STEP_H, 1.36))
    save("step_down.png", bat_toggle(False, STEP_W, STEP_H, 1.36))
    save("push_on.png", push_button(True))
    save("push_off.png", push_button(False))
    save("lamp.png", filmstrip([jewel(False), jewel(True)]))
    save("patch_cord.png", patch_cord_strip())
    blank = Image.new("RGBA", (JACK_TAP, JACK_TAP), (0, 0, 0, 0))
    save("jack_tap_on.png", blank)
    save("jack_tap_off.png", blank)
    save("wave_window.png", wave_window_strip())
    save("len_lamps.png", len_lamps_strip())
    save("line_plate.png", line_plate())
    for wd in pages["LINE"]:
        if wd["kind"] == "radio" and wd["text"]:
            save(wd["img"] + "_on.png", legend_button(wd["text"], True, wd["w"], wd["h"]))
            save(wd["img"] + "_off.png", legend_button(wd["text"], False, wd["w"], wd["h"]))

    bgs = {}
    for name, fn in (("LINE", draw_line_tab), ("SHIFT", draw_shift_tab), ("PULSE", draw_pulse_tab), ("TRIP", draw_trip_tab)):
        big, _ws = fn()
        bgs[name] = big.resize((W, HT), Image.LANCZOS).convert("RGB")
        bgs[name].save(os.path.join(a.out, "bg_%s.png" % name.lower()), optimize=True)

    bg_bent = bent_board.render_page(bent_spec.SPEC)
    bg_bent.save(os.path.join(a.out, "bg_bent.png"), optimize=True)
    for n, im in bent_board.make_assets(bent_spec.SPEC).items():
        save(n, im)

    with open(os.path.join(a.out, "TUI.json"), "w", encoding="utf-8", newline="\n") as f:
        f.write(dump_json(build_tui(pages)) + "\n")
    with open(os.path.join(a.out, "Q-Links.json"), "w", encoding="utf-8", newline="\n") as f:
        f.write(dump_json(build_qlinks()) + "\n")

    if a.preview or a.screenshot:
        renders = {name: render_preview(bgs[name], pages[name], assets, qrects(pages[name])[0]).convert("RGB")
                   for name in TABS[:4]}
        if a.screenshot:
            os.makedirs(os.path.dirname(os.path.abspath(a.screenshot)), exist_ok=True)
            renders["LINE"].save(a.screenshot, optimize=True)
    if a.preview:
        os.makedirs(a.preview, exist_ok=True)
        for name in TABS[:4]:
            renders[name].save(os.path.join(a.preview, "Linez - %s.png" % name))
        bent_board.page_with_widgets(bg_bent, bent_spec.SPEC, assets, bent_spec.DEMO).convert("RGB").save(
            os.path.join(a.preview, "Linez - BENT.png"))
    total = sum(os.path.getsize(os.path.join(a.out, n)) for n in os.listdir(a.out))
    print("make_skin: %d files, %.1f KB" % (len(os.listdir(a.out)), total / 1024))


if __name__ == "__main__":
    main()
