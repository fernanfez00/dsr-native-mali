#!/usr/bin/env python3
"""Builds the Button icons sets (Controls > Controller) for the Switch game's icon atlas.

The Switch game keeps its button icons in the font archive's DSFont24_1000 (684x684 BC3, 10 levels, block-linear;
cells of about 33 px: Y X B A, - +, L R ZL ZR, stick clicks, d-pads, ...). PC button mods replace the PC version's
DSFont24_1004 instead (1024x1024, 56 px cells, another order). This takes each icon a set needs from a PC mod's
atlas, fits it into the Switch cell with the same meaning, keeps the Switch's own d-pads, symbols and element icons,
then rebuilds the levels and encodes them as BC3 in the Switch layout, ready to be uploaded in place of the game's.

Only the set's own icons are kept: the output is a patch (the BC3 blocks of the replaced icons, at their offsets in
the block-linear data), applied at run time to the atlas the game loaded from the player's copy. No block that holds
any of the game's own texels is in it (the d-pads, symbols and element icons stay the game's), so the app carries no
game art.

Two variants per set: "position" (each icon where that button sits: Switch B is the bottom button) and "label"
(face_buttons = label: the button with the same name does the job, so the face icons trade places).

Usage:
  convert.py <switch atlas blob> <pc mod dds> <set name> <out dir> [--swizzle path/to/swizzle]
The Switch atlas blob is DSFont24_1000's 948,224 data bytes (font/english/dsfont24.tpf.dcx in dvdbnd1.bdt).
Needs Pillow and numpy. Build the swizzle helper with:
  g++ -std=c++17 -O2 -Isrc tools/button_icons/swizzle.cpp src/hle/nvn/layout.cpp -o swizzle

Icon sets: PlayStation 3 icons by luizclaudio98, Xbox 360 icons by LockedDream (Nexus Mods), used as free modder
resources.
"""
import argparse
import io
import os
import struct
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

W = H = 684
FORMAT_BC3 = 68
LEVELS = 10

# Switch cells (x0, y0, x1, y1) in DSFont24_1000, from the icons' own outlines.
SWITCH = {
    "Y": (5, 2, 35, 32), "X": (38, 2, 69, 32), "B": (72, 2, 102, 32), "A": (105, 2, 135, 32),
    "MINUS": (138, 2, 169, 32), "PLUS": (172, 2, 202, 32),
    "L": (206, 6, 236, 31), "R": (239, 6, 269, 31), "ZL": (273, 2, 303, 33), "ZR": (307, 2, 336, 33),
    "LCLICK": (341, 2, 367, 33), "RCLICK": (374, 2, 401, 33),
    "LROT": (4, 40, 37, 65), "RROT": (44, 40, 77, 65),
    "LSTICK": (202, 36, 231, 65), "RSTICK": (233, 36, 262, 65),
    "L_LEFT": (5, 102, 36, 131), "L_RIGHT": (38, 102, 69, 131), "L_UP": (72, 102, 101, 133), "L_DOWN": (106, 102, 135, 133),
    "R_LEFT": (139, 102, 169, 131), "R_RIGHT": (172, 102, 203, 131), "R_UP": (206, 102, 235, 133), "R_DOWN": (239, 102, 268, 132),
    "PLUS2": (507, 102, 537, 133), "MINUS2": (539, 102, 570, 133),
}

# PC atlas cells (DSFont24_1004, 1024x1024): row 0 at y 0-53, row 1 at y 53-106, 18 cells each, in this order.
PC_ROW0 = ["TOP", "LEFT", "RIGHT", "BOTTOM", "DPAD_UD", "SELECT", "R1", "R2", "L1", "L2", "RS", "LS", "COPY",
           "DPAD_LR", "DPAD_UD2", "START", "RS_ALL", "LS_ALL"]
PC_ROW1 = ["DPAD_D", "DPAD_R", "DPAD_L", "L3", "R3", "LS_DOWN", "LS_RIGHT", "LS_LEFT", "LS_UP", "LS_UD", "LS_LR",
           "RS_DOWN", "RS_RIGHT", "RS_LEFT", "RS_UP", "RS_UD", "DPAD_U", "RS_LR"]

# Switch cell <- PC cell. Face buttons by position: Switch Y is the left button, X the top, B the bottom, A the right.
COMMON = {
    "MINUS": "SELECT", "MINUS2": "SELECT", "PLUS": "START", "PLUS2": "START",
    "L": "L1", "R": "R1", "ZL": "L2", "ZR": "R2",
    "LROT": "LS_ALL", "RROT": "RS_ALL", "LSTICK": "LS", "RSTICK": "RS",
    "L_LEFT": "LS_LEFT", "L_RIGHT": "LS_RIGHT", "L_UP": "LS_UP", "L_DOWN": "LS_DOWN",
    "R_LEFT": "RS_LEFT", "R_RIGHT": "RS_RIGHT", "R_UP": "RS_UP", "R_DOWN": "RS_DOWN",
}
FACE_POSITION = {"Y": "LEFT", "X": "TOP", "B": "BOTTOM", "A": "RIGHT"}
# face_buttons = label: Android's A (bottom on these pads) does the Switch A job, B (right) the B job, X (left) the X
# job, Y (top) the Y job.
FACE_LABEL = {"Y": "TOP", "X": "LEFT", "B": "RIGHT", "A": "BOTTOM"}
# Stick clicks: PlayStation sets have L3 / R3 icons; the Xbox 360 set uses its plain LS / RS.
CLICKS = {"playstation": {"LCLICK": "L3", "RCLICK": "R3"}, "x360": {"LCLICK": "LS", "RCLICK": "RS"}}


def pc_cells(im):
    """The PC atlas's cells (rows 0 and 1) by name, from the icons' outlines."""
    a = np.asarray(im)[:, :, 3] > 24
    out = {}
    for names, (y0, y1) in ((PC_ROW0, (0, 53)), (PC_ROW1, (53, 106))):
        cols = a[y0:y1].any(0)
        segs, s = [], None
        for x, c in enumerate(list(cols) + [False]):
            if c and s is None:
                s = x
            if not c and s is not None:
                if x - s >= 4:
                    segs.append((s, x))
                s = None
        if len(segs) != len(names):
            sys.exit(f"PC atlas: {len(segs)} cells in rows {y0}-{y1}, expected {len(names)}")
        for name, (x0, x1) in zip(names, segs):
            ys = np.where(a[y0:y1, x0:x1].any(1))[0]
            out[name] = (x0, y0 + int(ys.min()), x1, y0 + int(ys.max()) + 1)
    return out


def dds_bc3(w, h, blocks):
    hdr = b"DDS " + struct.pack("<7I", 124, 0x81007, h, w, len(blocks), 0, 1) + b"\0" * 44
    hdr += struct.pack("<2I4s5I", 32, 4, b"DXT5", 0, 0, 0, 0, 0) + struct.pack("<5I", 0x1000, 0, 0, 0, 0)
    return hdr + blocks


def level_dims(lv):
    return max(1, W >> lv), max(1, H >> lv)


def run_swizzle(tool, mode, src, dst):
    subprocess.run([tool, mode, str(W), str(H), str(FORMAT_BC3), str(LEVELS), src, dst], check=True,
                   stdout=subprocess.DEVNULL)


def switch_level0(blob_path, tool, tmp):
    lin = os.path.join(tmp, "switch_linear.bc3")
    run_swizzle(tool, "unpack", blob_path, lin)
    data = open(lin, "rb").read()
    bw, bh = (W + 3) // 4, (H + 3) // 4
    im = Image.open(io.BytesIO(dds_bc3(bw * 4, bh * 4, data[: bw * bh * 16])))
    im.load()
    return im.convert("RGBA").crop((0, 0, W, H))


def fit(icon, box):
    """The icon scaled to fit the box (keeping its shape), centred in a box-sized transparent image."""
    bw, bh = box[2] - box[0], box[3] - box[1]
    s = min(bw / icon.width, bh / icon.height)
    nw, nh = max(1, round(icon.width * s)), max(1, round(icon.height * s))
    # Scale with premultiplied alpha (no dark fringes from transparent texels' colour).
    a = np.asarray(icon).astype(np.float32) / 255.0
    a[:, :, :3] *= a[:, :, 3:4]
    p = Image.fromarray((a * 255).astype(np.uint8), "RGBA").resize((nw, nh), Image.LANCZOS)
    q = np.asarray(p).astype(np.float32) / 255.0
    q[:, :, :3] = np.where(q[:, :, 3:4] > 0, q[:, :, :3] / np.maximum(q[:, :, 3:4], 1e-6), 0)
    out = Image.new("RGBA", (bw, bh), (0, 0, 0, 0))
    out.paste(Image.fromarray(np.clip(q * 255 + 0.5, 0, 255).astype(np.uint8), "RGBA"), ((bw - nw) // 2, (bh - nh) // 2))
    return out


def compose(switch, pc, mapping):
    out = switch.copy()
    cells = pc_cells(pc)
    for dst, src in mapping.items():
        box = SWITCH[dst]
        x0, y0, x1, y1 = box
        # Clear the Switch icon (and its 1-texel rim) first.
        clear = Image.new("RGBA", (x1 - x0 + 2, y1 - y0 + 2), (0, 0, 0, 0))
        out.paste(clear, (x0 - 1, y0 - 1))
        out.paste(fit(pc.crop(cells[src]), box), (x0, y0))
    return out


def mip_chain(im):
    levels = [im]
    a = np.asarray(im).astype(np.float32) / 255.0
    a[:, :, :3] *= a[:, :, 3:4]
    pre = Image.fromarray((a * 255 + 0.5).astype(np.uint8), "RGBA")
    for lv in range(1, LEVELS):
        w, h = level_dims(lv)
        p = pre.resize((w, h), Image.BOX)
        q = np.asarray(p).astype(np.float32) / 255.0
        q[:, :, :3] = np.where(q[:, :, 3:4] > 0, q[:, :, :3] / np.maximum(q[:, :, 3:4], 1e-6), 0)
        levels.append(Image.fromarray(np.clip(q * 255 + 0.5, 0, 255).astype(np.uint8), "RGBA"))
    return levels


def to565(c):
    c = np.clip(c, 0, 255)
    return ((np.round(c[..., 0] * 31 / 255).astype(np.uint32) << 11) | (np.round(c[..., 1] * 63 / 255).astype(np.uint32) << 5)
            | np.round(c[..., 2] * 31 / 255).astype(np.uint32))


def from565(v):
    r = ((v >> 11) & 31).astype(np.float32) * 255 / 31
    g = ((v >> 5) & 63).astype(np.float32) * 255 / 63
    b = (v & 31).astype(np.float32) * 255 / 31
    return np.stack([r, g, b], -1)


def encode_bc3(im):
    """BC3 blocks of an RGBA image (rows of blocks, tightly packed), block by block in numpy."""
    w, h = im.size
    bw, bh = (w + 3) // 4, (h + 3) // 4
    a = np.zeros((bh * 4, bw * 4, 4), np.float32)
    a[:h, :w] = np.asarray(im).astype(np.float32)
    if w < bw * 4:
        a[:h, w:] = a[:h, w - 1:w]
    if h < bh * 4:
        a[h:, :] = a[h - 1:h, :]
    blk = a.reshape(bh, 4, bw, 4, 4).transpose(0, 2, 1, 3, 4).reshape(-1, 16, 4)
    n = blk.shape[0]
    # Alpha: 8-value mode (a0 > a1); exact for fully transparent / opaque blocks.
    al = blk[:, :, 3]
    a0 = np.round(al.max(1)).astype(np.int32)
    a1 = np.round(al.min(1)).astype(np.int32)
    same = a0 == a1
    a0 = np.where(same & (a0 < 255), a0 + 1, a0)
    a1 = np.where(same & (a0 == 255) & (a1 == 255), 254, a1)
    pal = np.stack([a0, a1] + [((7 - i) * a0 + i * a1) / 7 for i in range(1, 7)], 1).astype(np.float32)  # n x 8
    ai = np.abs(al[:, :, None] - pal[:, None, :]).argmin(2).astype(np.uint64)  # n x 16
    abits = np.zeros(n, np.uint64)
    for i in range(16):
        abits |= ai[:, i] << np.uint64(3 * i)
    # Colour: endpoints along the block's main axis (opaque texels only), 4-colour mode (c0 > c1).
    rgb = blk[:, :, :3]
    wgt = (al > 8).astype(np.float32)
    wsum = np.maximum(wgt.sum(1, keepdims=True), 1)
    mean = (rgb * wgt[:, :, None]).sum(1) / wsum
    d = (rgb - mean[:, None, :]) * wgt[:, :, None]
    cov = np.einsum("nki,nkj->nij", d, d)
    axis = np.ones((n, 3), np.float32)
    for _ in range(4):  # power iteration
        axis = np.einsum("nij,nj->ni", cov, axis)
        axis /= np.maximum(np.linalg.norm(axis, axis=1, keepdims=True), 1e-6)
    t = np.einsum("nki,ni->nk", rgb - mean[:, None, :], axis)
    t = np.where(wgt > 0, t, np.nan)
    tmin = np.nan_to_num(np.nanmin(t, 1), nan=0.0)
    tmax = np.nan_to_num(np.nanmax(t, 1), nan=0.0)
    e0 = mean + axis * tmax[:, None]
    e1 = mean + axis * tmin[:, None]
    c0 = to565(e0)
    c1 = to565(e1)
    swap = c0 < c1
    c0, c1 = np.where(swap, c1, c0), np.where(swap, c0, c1)
    eq = c0 == c1
    c0 = np.where(eq & (c0 < 0xFFFF), c0 + 1, c0)
    c1 = np.where(eq & (c0 == 0xFFFF) & (c1 == 0xFFFF), 0xFFFE, c1)
    p0, p1 = from565(c0), from565(c1)
    cpal = np.stack([p0, p1, (2 * p0 + p1) / 3, (p0 + 2 * p1) / 3], 1)  # n x 4 x 3
    dist = ((rgb[:, :, None, :] - cpal[:, None, :, :]) ** 2).sum(3)
    ci = dist.argmin(2).astype(np.uint32)
    cbits = np.zeros(n, np.uint32)
    for i in range(16):
        cbits |= ci[:, i] << np.uint32(2 * i)
    out = np.zeros((n, 16), np.uint8)
    out[:, 0] = a0
    out[:, 1] = a1
    for i in range(6):
        out[:, 2 + i] = ((abits >> np.uint64(8 * i)) & np.uint64(255)).astype(np.uint8)
    out[:, 8] = c0 & 255
    out[:, 9] = c0 >> 8
    out[:, 10] = c1 & 255
    out[:, 11] = c1 >> 8
    for i in range(4):
        out[:, 12 + i] = (cbits >> np.uint32(8 * i)) & 255
    return out.tobytes()


def game_mask(switch, mapping):
    """Texels that come from the game's own atlas in the composed image (kept icons), as an RGBA image whose alpha
    marks them; replaced cells are cleared."""
    a = np.asarray(switch).copy()
    for dst in mapping:
        x0, y0, x1, y1 = SWITCH[dst]
        a[y0 - 1:y1 + 1, x0 - 1:x1 + 1] = 0
    m = np.zeros_like(a)
    m[:, :, 3] = np.where(a[:, :, 3] > 0, 255, 0)
    return Image.fromarray(m, "RGBA")


def replaced_mask(mapping):
    m = np.zeros((H, W, 4), np.uint8)
    for dst in mapping:
        x0, y0, x1, y1 = SWITCH[dst]
        m[y0 - 1:y1 + 1, x0 - 1:x1 + 1, 3] = 255
    return Image.fromarray(m, "RGBA")


def owned_blocks(game, repl, lv):
    """Per block of level lv: True where the block holds replaced texels and none of the game's (at this level)."""
    w, h = level_dims(lv)
    bw, bh = (w + 3) // 4, (h + 3) // 4
    def cover(im):
        a = np.asarray(im.resize((w, h), Image.BOX))[:, :, 3] > 0
        p = np.zeros((bh * 4, bw * 4), bool)
        p[:h, :w] = a
        return p.reshape(bh, 4, bw, 4).any(axis=(1, 3))
    return cover(repl) & ~cover(game)


def fnv_words(data):
    """The renderer's identification hash (FNV-1a over 8-byte words, as SampleHash's atlas check)."""
    h = 1469598103934665603
    for i in range(0, len(data), 8):
        v = int.from_bytes(data[i:i + 8].ljust(8, b"\0"), "little")
        h = ((h ^ v) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("switch_blob")
    ap.add_argument("pc_dds")
    ap.add_argument("set", choices=["playstation", "x360"])
    ap.add_argument("out_dir")
    ap.add_argument("--swizzle", default="./swizzle")
    ap.add_argument("--preview", action="store_true")
    a = ap.parse_args()
    blob_bytes = open(a.switch_blob, "rb").read()
    print(f"Switch atlas: {len(blob_bytes)} bytes, hash {fnv_words(blob_bytes):016x}")
    pc = Image.open(a.pc_dds)
    pc.load()
    pc = pc.convert("RGBA")
    os.makedirs(a.out_dir, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        switch = switch_level0(a.switch_blob, a.swizzle, tmp)
        for variant, face in (("position", FACE_POSITION), ("label", FACE_LABEL)):
            mapping = dict(COMMON)
            mapping.update(face)
            mapping.update(CLICKS[a.set])
            im = compose(switch, pc, mapping)
            if a.preview:
                im.save(os.path.join(a.out_dir, f"{a.set}_{variant}.png"))
            lin = os.path.join(tmp, "linear.bc3")
            msk = os.path.join(tmp, "mask.bin")
            game, repl = game_mask(switch, mapping), replaced_mask(mapping)
            with open(lin, "wb") as f, open(msk, "wb") as g:
                for lv, level in enumerate(mip_chain(im)):
                    f.write(encode_bc3(level))
                    own = owned_blocks(game, repl, lv).reshape(-1)
                    g.write(np.repeat(np.where(own, 255, 0).astype(np.uint8), 16).tobytes())
            blob, mask = os.path.join(tmp, "blob.bin"), os.path.join(tmp, "mask_swz.bin")
            run_swizzle(a.swizzle, "pack", lin, blob)
            run_swizzle(a.swizzle, "pack", msk, mask)
            ours, own = open(blob, "rb").read(), open(mask, "rb").read()
            # Patch: "DSRI", version 1, the atlas hash it applies to, the entry count, then (offset, 16 bytes) each.
            entries = [o for o in range(0, len(ours), 16) if own[o] == 255]
            out = os.path.join(a.out_dir, f"{a.set}_{variant}.dsri")
            with open(out, "wb") as f:
                f.write(b"DSRI" + struct.pack("<IQI", 1, fnv_words(blob_bytes), len(entries)))
                for o in entries:
                    f.write(struct.pack("<I", o) + ours[o:o + 16])
            if a.preview:
                # What the app makes: the game's atlas with the patch.
                patched = bytearray(blob_bytes)
                for o in entries:
                    patched[o:o + 16] = ours[o:o + 16]
                pb = os.path.join(tmp, "patched.bin")
                open(pb, "wb").write(patched)
                switch_level0(pb, a.swizzle, tmp).save(os.path.join(a.out_dir, f"{a.set}_{variant}_patched.png"))
            print(f"{out}: {len(entries)} blocks, {os.path.getsize(out)} bytes")


if __name__ == "__main__":
    main()
