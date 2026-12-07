#!/usr/bin/env python3
"""
Generate pure-black AMOLED RetroArch touchscreen overlays tailored for the
Nokia Lumia 1020 (768x1280 portrait AMOLED):

1. lumia-j2me-portrait.cfg
   - Top 768x650 kept completely clear for Nokia J2ME 240x320/176x208 games
   - Bottom half: Classic Nokia navigation cluster (L-Soft, R-Soft, D-Pad, OK)
     + full 3x4 Nokia T9 numeric keypad (1-9, *, 0, #) + MENU/SAVE/LOAD/FF/EXIT

2. lumia-handheld-portrait.cfg
   - Top 768x580 kept completely clear for GBA/NES/GBC/SNES/PS1/Mr.Boom/2048
   - Bottom half: Ergonomic pure-black AMOLED handheld pad (L/R/L2/R2, D-Pad
     with diagonal hitboxes, ABXY diamond, SELECT/START, MENU/SAVE/LOAD/FF/EXIT)
"""

import os
from pathlib import Path
import struct
import zlib

# Crisp 5x7 uppercase/digit/symbol bitmap font (each row is 5 bits, MSB left)
FONT_5X7 = {
    " ": [0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00],
    "0": [0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E],
    "1": [0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E],
    "2": [0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F],
    "3": [0x1F, 0x02, 0x04, 0x06, 0x01, 0x11, 0x0E],
    "4": [0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02],
    "5": [0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E],
    "6": [0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E],
    "7": [0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08],
    "8": [0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E],
    "9": [0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C],
    "*": [0x00, 0x15, 0x0E, 0x1F, 0x0E, 0x15, 0x00],
    "#": [0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A],
    "-": [0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00],
    "+": [0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00],
    "^": [0x04, 0x0E, 0x1F, 0x00, 0x00, 0x00, 0x00],
    "v": [0x00, 0x00, 0x00, 0x1F, 0x0E, 0x04, 0x00],
    "<": [0x02, 0x06, 0x0E, 0x1E, 0x0E, 0x06, 0x02],
    ">": [0x08, 0x0C, 0x0E, 0x0F, 0x0E, 0x0C, 0x08],
    "A": [0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11],
    "B": [0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E],
    "C": [0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E],
    "D": [0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C],
    "E": [0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F],
    "F": [0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10],
    "G": [0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F],
    "H": [0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11],
    "I": [0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E],
    "J": [0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C],
    "K": [0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11],
    "L": [0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F],
    "M": [0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11],
    "N": [0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11],
    "O": [0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E],
    "P": [0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10],
    "Q": [0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D],
    "R": [0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11],
    "S": [0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E],
    "T": [0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04],
    "U": [0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E],
    "V": [0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04],
    "W": [0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11],
    "X": [0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11],
    "Y": [0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04],
    "Z": [0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F],
}


def write_png(path: Path, w: int, h: int, rgba: bytearray):
    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    raw = bytearray()
    stride = w * 4
    for y in range(h):
        raw.append(0)
        raw.extend(rgba[y * stride : (y + 1) * stride])
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(bytes(raw), 6))
        + chunk(b"IEND", b"")
    )
    path.write_bytes(png)


def render_button_png(
    path: Path,
    label: str,
    w: int,
    h: int,
    border_rgb: tuple[int, int, int],
    fill_rgb: tuple[int, int, int] = (14, 21, 32),
    text_rgb: tuple[int, int, int] = (238, 246, 255),
    circle: bool = False,
    alpha: int = 235,
):
    buf = bytearray(w * h * 4)
    br = min(w, h) // 5 if not circle else min(w, h) // 2
    thick = max(3, min(w, h) // 26)
    cx, cy = (w - 1) / 2.0, (h - 1) / 2.0

    for y in range(h):
        for x in range(w):
            if circle:
                dx = (x - cx) / ((w - 2) / 2.0)
                dy = (y - cy) / ((h - 2) / 2.0)
                d = (dx * dx + dy * dy) ** 0.5
                if d > 1.0:
                    continue
                is_border = d >= 1.0 - (thick / (min(w, h) / 2.0))
            else:
                # Rounded rect SDF
                rx = max(0.0, abs(x - cx) - (w / 2.0 - br - 1))
                ry = max(0.0, abs(y - cy) - (h / 2.0 - br - 1))
                dist = (rx * rx + ry * ry) ** 0.5 - br
                if dist > 0.0:
                    continue
                is_border = dist > -thick

            r, g, b = border_rgb if is_border else fill_rgb
            a = 255 if is_border else alpha
            idx = (y * w + x) * 4
            buf[idx] = r
            buf[idx + 1] = g
            buf[idx + 2] = b
            buf[idx + 3] = a

    # Draw centered label (preserve lowercase 'v' for down-arrow glyph)
    lbl = "".join(ch if ch in FONT_5X7 else ch.upper() for ch in label)
    max_scale_x = max(1, int((w * 0.72) // max(1, len(lbl) * 6 - 1)))
    max_scale_y = max(1, int((h * 0.44) // 7))
    scale = max(2, min(6, max_scale_x, max_scale_y))
    tw = (len(lbl) * 6 - 1) * scale
    th = 7 * scale
    ox = (w - tw) // 2
    oy = (h - th) // 2
    tr, tg, tb = text_rgb
    for ci, ch in enumerate(lbl):
        glyph = FONT_5X7.get(ch, FONT_5X7[" "])
        for row_i, bits in enumerate(glyph):
            for col_i in range(5):
                if bits & (1 << (4 - col_i)):
                    px0 = ox + (ci * 6 + col_i) * scale
                    py0 = oy + row_i * scale
                    for sy in range(scale):
                        yy = py0 + sy
                        if 0 <= yy < h:
                            for sx in range(scale):
                                xx = px0 + sx
                                if 0 <= xx < w:
                                    idx = (yy * w + xx) * 4
                                    buf[idx] = tr
                                    buf[idx + 1] = tg
                                    buf[idx + 2] = tb
                                    buf[idx + 3] = 255

    write_png(path, w, h, buf)


def write_overlay(out_dir: Path, cfg_name: str, items: list[tuple]):
    """
    items: list of (desc, x, y, shape, rx, ry, img_name_or_None)
    """
    lines = [
        "overlays = 1",
        "overlay0_full_screen = true",
        "overlay0_normalized = true",
        "overlay0_range_mod = 1.15",
        "overlay0_alpha_mod = 1.0",
        f"overlay0_descs = {len(items)}",
        "",
    ]
    for i, (desc, x, y, shape, rx, ry, img) in enumerate(items):
        lines.append(f'overlay0_desc{i} = "{desc},{x:.5f},{y:.5f},{shape},{rx:.5f},{ry:.5f}"')
        if img:
            lines.append(f"overlay0_desc{i}_overlay = img/{img}")
    (out_dir / cfg_name).write_text("\n".join(lines) + "\n", encoding="utf-8")


def main():
    out_dir = Path("build-linux/lumia-games/lumia-overlays")
    img_dir = out_dir / "img"
    img_dir.mkdir(parents=True, exist_ok=True)

    CYAN = (0, 216, 255)
    EMERALD = (56, 239, 125)
    AMBER = (255, 179, 0)
    CORAL = (255, 82, 104)
    SLATE = (92, 118, 148)
    DARK = (11, 17, 26)
    DARK_HI = (18, 30, 44)

    # Utility pills
    for fname, lbl, col in [
        ("util_menu.png", "MENU", CYAN),
        ("util_save.png", "SAVE", EMERALD),
        ("util_load.png", "LOAD", AMBER),
        ("util_ff.png", "FF", SLATE),
        ("util_exit.png", "EXIT", CORAL),
        ("btn_select.png", "SEL", SLATE),
        ("btn_start.png", "START", CYAN),
        ("btn_lsoft.png", "L-SOFT", CYAN),
        ("btn_rsoft.png", "R-SOFT", CYAN),
        ("btn_l.png", "L", SLATE),
        ("btn_r.png", "R", SLATE),
        ("btn_l2.png", "L2", SLATE),
        ("btn_r2.png", "R2", SLATE),
    ]:
        render_button_png(img_dir / fname, lbl, 140, 64, col, DARK)

    # Directional arrows & OK
    render_button_png(img_dir / "dpad_u.png", "^", 104, 104, CYAN, DARK_HI)
    render_button_png(img_dir / "dpad_d.png", "v", 104, 104, CYAN, DARK_HI)
    render_button_png(img_dir / "dpad_l.png", "<", 104, 104, CYAN, DARK_HI)
    render_button_png(img_dir / "dpad_r.png", ">", 104, 104, CYAN, DARK_HI)
    render_button_png(img_dir / "btn_ok.png", "OK", 112, 112, EMERALD, (14, 34, 26), (170, 255, 200), circle=True)

    # ABXY round buttons
    render_button_png(img_dir / "btn_a.png", "A", 116, 116, EMERALD, (12, 30, 22), circle=True)
    render_button_png(img_dir / "btn_b.png", "B", 116, 116, CORAL, (34, 14, 20), circle=True)
    render_button_png(img_dir / "btn_x.png", "X", 116, 116, CYAN, (12, 26, 36), circle=True)
    render_button_png(img_dir / "btn_y.png", "Y", 116, 116, AMBER, (34, 26, 10), circle=True)

    # Nokia T9 numpad keys
    for key, fname, col in [
        ("1", "t9_1.png", SLATE),
        ("2", "t9_2.png", CYAN),
        ("3", "t9_3.png", SLATE),
        ("4", "t9_4.png", CYAN),
        ("5", "t9_5.png", EMERALD),
        ("6", "t9_6.png", CYAN),
        ("7", "t9_7.png", SLATE),
        ("8", "t9_8.png", CYAN),
        ("9", "t9_9.png", SLATE),
        ("*", "t9_star.png", AMBER),
        ("0", "t9_0.png", SLATE),
        ("#", "t9_hash.png", AMBER),
    ]:
        render_button_png(img_dir / fname, key, 112, 86, col, DARK_HI)

    # === 1. NOKIA J2ME PORTRAIT OVERLAY (bottom half y=0.54..0.98) ===
    # FreeJ2ME-Plus RetroPad mapping:
    #   up/down/left/right = D-Pad, y = OK/Fire, select = L-Soft, start = R-Soft
    #   1=l, 2=l_y_minus, 3=r, 4=l_x_minus, 5=l3, 6=l_x_plus, 7=b, 8=l_y_plus, 9=a
    #   *=l2, 0=x, #=r2
    j2me_items = [
        # Utility bar (y = 0.545)
        ("menu_toggle",         0.11, 0.545, "rect", 0.090, 0.025, "util_menu.png"),
        ("save_state",          0.305, 0.545, "rect", 0.090, 0.025, "util_save.png"),
        ("load_state",          0.500, 0.545, "rect", 0.090, 0.025, "util_load.png"),
        ("toggle_fast_forward", 0.695, 0.545, "rect", 0.090, 0.025, "util_ff.png"),
        ("quit",                0.890, 0.545, "rect", 0.090, 0.025, "util_exit.png"),

        # Left side: L-Soft, R-Soft, D-Pad + OK
        ("select", 0.135, 0.630, "rect",   0.105, 0.032, "btn_lsoft.png"),
        ("start",  0.365, 0.630, "rect",   0.105, 0.032, "btn_rsoft.png"),
        ("up",     0.250, 0.720, "rect",   0.072, 0.048, "dpad_u.png"),
        ("down",   0.250, 0.910, "rect",   0.072, 0.048, "dpad_d.png"),
        ("left",   0.100, 0.815, "rect",   0.072, 0.048, "dpad_l.png"),
        ("right",  0.400, 0.815, "rect",   0.072, 0.048, "dpad_r.png"),
        ("y",      0.250, 0.815, "radial", 0.070, 0.045, "btn_ok.png"),

        # Right side: Classic 3x4 Nokia T9 keypad
        ("l",         0.585, 0.640, "rect", 0.068, 0.038, "t9_1.png"),
        ("l_y_minus", 0.735, 0.640, "rect", 0.068, 0.038, "t9_2.png"),
        ("r",         0.885, 0.640, "rect", 0.068, 0.038, "t9_3.png"),

        ("l_x_minus", 0.585, 0.740, "rect", 0.068, 0.038, "t9_4.png"),
        ("l3",        0.735, 0.740, "rect", 0.068, 0.038, "t9_5.png"),
        ("l_x_plus",  0.885, 0.740, "rect", 0.068, 0.038, "t9_6.png"),

        ("b",         0.585, 0.840, "rect", 0.068, 0.038, "t9_7.png"),
        ("l_y_plus",  0.735, 0.840, "rect", 0.068, 0.038, "t9_8.png"),
        ("a",         0.885, 0.840, "rect", 0.068, 0.038, "t9_9.png"),

        ("l2",        0.585, 0.940, "rect", 0.068, 0.038, "t9_star.png"),
        ("x",         0.735, 0.940, "rect", 0.068, 0.038, "t9_0.png"),
        ("r2",        0.885, 0.940, "rect", 0.068, 0.038, "t9_hash.png"),
    ]
    write_overlay(out_dir, "lumia-j2me-portrait.cfg", j2me_items)

    # === 2. HANDHELD PORTRAIT OVERLAY (GBA/NES/GBC/SNES/PS1/Mr.Boom/2048) ===
    handheld_items = [
        # Utility bar (y = 0.515)
        ("menu_toggle",         0.110, 0.515, "rect", 0.090, 0.025, "util_menu.png"),
        ("save_state",          0.305, 0.515, "rect", 0.090, 0.025, "util_save.png"),
        ("load_state",          0.500, 0.515, "rect", 0.090, 0.025, "util_load.png"),
        ("toggle_fast_forward", 0.695, 0.515, "rect", 0.090, 0.025, "util_ff.png"),
        ("quit",                0.890, 0.515, "rect", 0.090, 0.025, "util_exit.png"),

        # Shoulder triggers (y = 0.595)
        ("l",  0.140, 0.595, "rect", 0.120, 0.030, "btn_l.png"),
        ("l2", 0.355, 0.595, "rect", 0.078, 0.026, "btn_l2.png"),
        ("r2", 0.645, 0.595, "rect", 0.078, 0.026, "btn_r2.png"),
        ("r",  0.860, 0.595, "rect", 0.120, 0.030, "btn_r.png"),

        # Left D-Pad + invisible diagonal hitboxes for smooth 8-way play
        ("up",         0.240, 0.695, "rect", 0.076, 0.052, "dpad_u.png"),
        ("down",       0.240, 0.875, "rect", 0.076, 0.052, "dpad_d.png"),
        ("left",       0.105, 0.785, "rect", 0.076, 0.052, "dpad_l.png"),
        ("right",      0.375, 0.785, "rect", 0.076, 0.052, "dpad_r.png"),
        ("left|up",    0.115, 0.700, "rect", 0.055, 0.040, None),
        ("right|up",   0.365, 0.700, "rect", 0.055, 0.040, None),
        ("left|down",  0.115, 0.870, "rect", 0.055, 0.040, None),
        ("right|down", 0.365, 0.870, "rect", 0.055, 0.040, None),

        # Right ABXY Diamond
        ("x", 0.760, 0.695, "radial", 0.078, 0.048, "btn_x.png"),
        ("b", 0.760, 0.875, "radial", 0.078, 0.048, "btn_b.png"),
        ("y", 0.625, 0.785, "radial", 0.078, 0.048, "btn_y.png"),
        ("a", 0.895, 0.785, "radial", 0.078, 0.048, "btn_a.png"),

        # Bottom SELECT / START
        ("select", 0.370, 0.950, "rect", 0.110, 0.028, "btn_select.png"),
        ("start",  0.630, 0.950, "rect", 0.110, 0.028, "btn_start.png"),
    ]
    write_overlay(out_dir, "lumia-handheld-portrait.cfg", handheld_items)
    print(f"Generated {len(list(img_dir.glob('*.png')))} PNGs + 2 overlays in {out_dir}")


if __name__ == "__main__":
    main()
