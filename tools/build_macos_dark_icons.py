"""Generate macOS Dark Mode icon variants for light-tile bundled apps.

Reads light-background icons from assets/icons/macos/apps/ and writes clean
256x256 obsidian-graphite Dark Mode squircle icons to assets/icons/macos/apps-dark/.
Uses edge-connected BFS flood fill + white-fringe color decontamination so enclosed
white regions (e.g. Chrome's inner ring, QQ's belly/eyes, Brave's face) stay intact.
"""

from collections import deque
import math
import os
from pathlib import Path
from PIL import Image, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parent.parent
APPS_DIR = ROOT / "assets" / "icons" / "macos" / "apps"
DARK_DIR = ROOT / "assets" / "icons" / "macos" / "apps-dark"

LIGHT_TILE_ICONS = [
    "chrome",
    "qq",
    "edge",
    "firefox",
    "brave",
    "blender",
    "mail",
    "notion",
    "slack",
    "notepad",
]

# Icons whose foreground is primarily dark monochrome strokes (invert to silver-white)
DARK_MONOCHROME_LOGOS = {"notion"}

# Icons with dark silhouettes that benefit from a gentle radial backlight on dark glass
SOFT_BACKLIGHT_ICONS = {"qq", "blender"}

# Full-bleed surface icons (envelope folds / lined notepad): darken neutral surface
# tones smoothly instead of stripping them, keeping every fold, line, and shadow intact.
SURFACE_DARKEN_ICONS = {"mail", "notepad"}


def rgb_lum(r: float, g: float, b: float) -> float:
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def rgb_sat(r: float, g: float, b: float) -> float:
    mx = max(r, g, b)
    mn = min(r, g, b)
    return (mx - mn) / mx if mx > 1e-5 else 0.0


def build_squircle_mask(sz: int, center: float, half: float, exp: float):
    """Returns (sdf_px_list, mask_a_list) for a continuous macOS squircle."""
    sdf = [0.0] * (sz * sz)
    mask = [0.0] * (sz * sz)
    for y in range(sz):
        ny = abs((y - center) / half)
        for x in range(sz):
            nx = abs((x - center) / half)
            d = (nx ** exp + ny ** exp) ** (1.0 / exp)
            gx = nx ** (exp - 1.0) if nx > 1e-5 else 0.0
            gy = ny ** (exp - 1.0) if ny > 1e-5 else 0.0
            dp = d ** (exp - 1.0) if d > 1e-5 else 1.0
            glen = max(1.0, math.sqrt(gx * gx + gy * gy) / dp)
            spx = (1.0 - d) * half / glen
            idx = y * sz + x
            sdf[idx] = spx
            a = max(0.0, min(1.0, spx + 0.5))
            mask[idx] = a
    return sdf, mask


def convert_to_dark(name: str, src_path: Path, dst_path: Path):
    im = Image.open(src_path).convert("RGBA")
    sz = 256
    if im.size != (sz, sz):
        im = im.resize((sz, sz), Image.Resampling.LANCZOS)
    px = im.load()

    # Locate tight alpha bounding box of the original icon (full alpha for surface-darken mode)
    min_x, min_y = sz, sz
    max_x, max_y = -1, -1
    for y in range(sz):
        for x in range(sz):
            if px[x, y][3] >= 20:
                if x < min_x: min_x = x
                if y < min_y: min_y = y
                if x > max_x: max_x = x
                if y > max_y: max_y = y
    if max_x < min_x:
        im.save(dst_path)
        return

    center = 127.5
    half = 114.0  # matches Apple macOS icon proportions (228x228 inside 256x256)
    exp = 4.6
    sdf, mask = build_squircle_mask(sz, center, half, exp)

    # Full-bleed surface darkening mode (preserves envelope folds, lined paper, shadows & pen)
    if name in SURFACE_DARKEN_ICONS:
        out = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
        op = out.load()
        for y in range(sz):
            grad_t = max(0.0, min(1.0, (y - (center - half)) / (half * 2.0)))
            base_r = (0x34 / 255.0) * (1.0 - grad_t) + (0x18 / 255.0) * grad_t
            base_g = (0x37 / 255.0) * (1.0 - grad_t) + (0x1A / 255.0) * grad_t
            base_b = (0x40 / 255.0) * (1.0 - grad_t) + (0x21 / 255.0) * grad_t
            for x in range(sz):
                idx = y * sz + x
                r, g, b, a = px[x, y][0] / 255.0, px[x, y][1] / 255.0, px[x, y][2] / 255.0, px[x, y][3] / 255.0
                if a < 0.02:
                    continue
                lum = rgb_lum(r, g, b)
                sat = rgb_sat(r, g, b)
                # Keep saturated elements (like Mail's blue @) vivid
                if sat >= 0.22:
                    op[x, y] = px[x, y]
                    continue
                # For neutral pixels: distinguish the pen (dark body + crisp specular) vs white surface
                if name == "notepad" and lum < 0.35:
                    # Keep pen dark/glossy with slight lift so it pops off the dark slate paper
                    nr = min(1.0, r * 1.15 + 0.04)
                    ng = min(1.0, g * 1.15 + 0.05)
                    nb = min(1.0, b * 1.18 + 0.07)
                    op[x, y] = (int(nr * 255 + 0.5), int(ng * 255 + 0.5), int(nb * 255 + 0.5), px[x, y][3])
                    continue
                # Map light neutral surface (0.72..1.0) onto dark slate with enhanced subtle fold/line contrast
                if lum >= 0.72:
                    rel = (lum - 0.94) * (2.6 if name == "mail" else 2.2)
                    nr = max(0.05, min(0.55, base_r + rel))
                    ng = max(0.05, min(0.57, base_g + rel))
                    nb = max(0.06, min(0.62, base_b + rel * 1.05))
                else:
                    # Mid-gray lines / soft shadows / pen chrome
                    nr = max(0.06, min(0.95, base_r + (lum - 0.65) * 0.55 + (0.12 if name == "notepad" and lum < 0.55 else 0.0)))
                    ng = max(0.06, min(0.95, base_g + (lum - 0.65) * 0.55 + (0.13 if name == "notepad" and lum < 0.55 else 0.0)))
                    nb = max(0.07, min(0.98, base_b + (lum - 0.65) * 0.58 + (0.15 if name == "notepad" and lum < 0.55 else 0.0)))
                # Subtle top rim on squircle icons
                spx = sdf[idx]
                if 0.0 < spx < 3.6:
                    rim = math.sin(math.pi * spx / 3.6)
                    ra = rim * (0.20 * (1.0 - grad_t) + 0.06)
                    nr = nr * (1.0 - ra) + ra
                    ng = ng * (1.0 - ra) + ra
                    nb = nb * (1.0 - ra) + ra
                if name == "mail":
                    # Enforce clean rounded squircle edge on Mail
                    ma = mask[idx]
                    if ma <= 0.001:
                        continue
                    na = a * ma
                else:
                    na = a
                op[x, y] = (
                    int(max(0.0, min(1.0, nr)) * 255 + 0.5),
                    int(max(0.0, min(1.0, ng)) * 255 + 0.5),
                    int(max(0.0, min(1.0, nb)) * 255 + 0.5),
                    int(max(0.0, min(1.0, na)) * 255 + 0.5),
                )
        out.save(dst_path)
        return

    # Locate the opaque white tile bounding box (alpha >= 220) to exclude the outer drop shadow
    omin_x, omin_y = sz, sz
    omax_x, omax_y = -1, -1
    for y in range(sz):
        for x in range(sz):
            if px[x, y][3] >= 220:
                if x < omin_x: omin_x = x
                if y < omin_y: omin_y = y
                if x > omax_x: omax_x = x
                if y > omax_y: omax_y = y
    if omax_x < omin_x:
        omin_x, omin_y, omax_x, omax_y = min_x, min_y, max_x, max_y

    crop = im.crop((omin_x, omin_y, omax_x + 1, omax_y + 1)).resize((sz, sz), Image.Resampling.LANCZOS)
    cp = crop.load()

    # Precompute normalized float RGBA array for the resampled crop
    cf = [(0.0, 0.0, 0.0, 0.0)] * (sz * sz)
    for y in range(sz):
        for x in range(sz):
            r, g, b, a = cp[x, y]
            cf[y * sz + x] = (r / 255.0, g / 255.0, b / 255.0, a / 255.0)

    # Measure actual tile white color from bright neutral pixels in 6.0 < sdf < 26.0
    wr, wg, wb, wc = 0.0, 0.0, 0.0, 0
    for y in range(sz):
        for x in range(sz):
            idx = y * sz + x
            if 6.0 < sdf[idx] < 26.0:
                r, g, b, a = cf[idx]
                if a >= 0.85 and rgb_lum(r, g, b) > 0.80 and rgb_sat(r, g, b) < 0.16:
                    wr += r
                    wg += g
                    wb += b
                    wc += 1
    tile_w = (wr / wc, wg / wc, wb / wc) if wc > 0 else (0.97, 0.97, 0.98)

    def dist_to_white(r: float, g: float, b: float) -> float:
        dr = r - tile_w[0]
        dg = g - tile_w[1]
        db = b - tile_w[2]
        return math.sqrt(dr * dr + dg * dg + db * db)

    def is_white_bg(r: float, g: float, b: float, a: float) -> bool:
        if a < 0.50:
            return True
        sat = rgb_sat(r, g, b)
        lum = rgb_lum(r, g, b)
        # Strip both the white squircle and any soft neutral/lightly-tinted baked drop shadows
        return ((dist_to_white(r, g, b) < 0.30 and sat < 0.18) or
                (lum > 0.78 and sat < 0.18) or
                (lum > 0.85 and sat < 0.25))

    # Edge-connected BFS over outer white neutral pixels & residual tile border
    is_bg = [False] * (sz * sz)
    q = deque()

    for y in range(sz):
        for x in range(sz):
            idx = y * sz + x
            r, g, b, a = cf[idx]
            # Drop anything translucent or outside the inner safe squircle border (eliminates ghost ring)
            if a < 0.50 or sdf[idx] < 6.0:
                is_bg[idx] = True
                q.append((x, y))
            elif sdf[idx] <= 10.0 and is_white_bg(r, g, b, a):
                is_bg[idx] = True
                q.append((x, y))

    # Also seed from the 4 edges of the crop box
    for i in range(sz):
        for x, y in ((i, 0), (i, sz - 1), (0, i), (sz - 1, i)):
            idx = y * sz + x
            if not is_bg[idx]:
                r, g, b, a = cf[idx]
                if is_white_bg(r, g, b, a):
                    is_bg[idx] = True
                    q.append((x, y))

    while q:
        x, y = q.popleft()
        for nx, ny in ((x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1)):
            if 0 <= nx < sz and 0 <= ny < sz:
                nidx = ny * sz + nx
                if not is_bg[nidx]:
                    r, g, b, a = cf[nidx]
                    if is_white_bg(r, g, b, a):
                        is_bg[nidx] = True
                        q.append((nx, ny))

    # Compute BFS distance (0=bg, 1..2=transition AA matte band, 3=interior foreground)
    dist = [3] * (sz * sz)
    for idx in range(sz * sz):
        if is_bg[idx]:
            dist[idx] = 0
    for step in (1, 2):
        to_mark = []
        for y in range(sz):
            for x in range(sz):
                idx = y * sz + x
                if dist[idx] == 3:
                    for nx, ny in ((x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1)):
                        if 0 <= nx < sz and 0 <= ny < sz and dist[ny * sz + nx] == step - 1:
                            to_mark.append(idx)
                            break
        for idx in to_mark:
            dist[idx] = step

    def sample_interior_color(cx: int, cy: int):
        for min_d in (3, 2):
            sr = sg = sb = sw = 0.0
            y0 = max(0, cy - 4)
            y1 = min(sz - 1, cy + 4)
            x0 = max(0, cx - 4)
            x1 = min(sz - 1, cx + 4)
            for ny in range(y0, y1 + 1):
                dy = ny - cy
                dy2 = dy * dy
                row = ny * sz
                for nx in range(x0, x1 + 1):
                    nidx = row + nx
                    if dist[nidx] >= min_d:
                        nr, ng, nb, na = cf[nidx]
                        if na >= 0.70 and (rgb_lum(nr, ng, nb) < 0.88 or rgb_sat(nr, ng, nb) > 0.18):
                            dx = nx - cx
                            w = 1.0 / (1.0 + dx * dx + dy2)
                            sr += nr * w
                            sg += ng * w
                            sb += nb * w
                            sw += w
            if sw > 0.0:
                return (sr / sw, sg / sw, sb / sw)
        return None

    # Build foreground RGBA with neighbor-guided closed-form white-matte unblending
    fg = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    fp = fg.load()
    is_mono_dark = name in DARK_MONOCHROME_LOGOS

    for y in range(sz):
        for x in range(sz):
            idx = y * sz + x
            d = dist[idx]
            if d == 0:
                continue
            r, g, b, a = cf[idx]
            if a < 0.02:
                continue

            if is_mono_dark:
                # Lift dark monochrome strokes to crisp silver-white on dark glass
                lum = rgb_lum(r, g, b)
                if d <= 2 and lum > 0.45:
                    na = max(0.0, min(1.0, (1.0 - lum) / 0.55)) * a
                else:
                    na = a
                sat = rgb_sat(r, g, b)
                if sat < 0.16 and lum < 0.65:
                    nr = 0.92 * (1.0 - lum * 0.18)
                    ng = 0.93 * (1.0 - lum * 0.18)
                    nb = 0.96 * (1.0 - lum * 0.18)
                else:
                    nr, ng, nb = r, g, b
                fp[x, y] = (
                    int(max(0.0, min(1.0, nr)) * 255 + 0.5),
                    int(max(0.0, min(1.0, ng)) * 255 + 0.5),
                    int(max(0.0, min(1.0, nb)) * 255 + 0.5),
                    int(max(0.0, min(1.0, na)) * 255 + 0.5),
                )
            elif d in (1, 2):
                # Neighbor-guided closed-form white-matte unblending on 2px AA rim only
                F = sample_interior_color(x, y)
                if F is not None:
                    fr, fg_, fb = F
                    dr = fr - tile_w[0]
                    dg = fg_ - tile_w[1]
                    db = fb - tile_w[2]
                    denom = dr * dr + dg * dg + db * db
                    if denom > 0.04:
                        dot = (r - tile_w[0]) * dr + (g - tile_w[1]) * dg + (b - tile_w[2]) * db
                        ea = max(0.0, min(1.0, dot / denom))
                        if ea > 0.05:
                            inv_r = max(0.0, min(1.0, (r - tile_w[0] * (1.0 - ea)) / ea))
                            inv_g = max(0.0, min(1.0, (g - tile_w[1] * (1.0 - ea)) / ea))
                            inv_b = max(0.0, min(1.0, (b - tile_w[2] * (1.0 - ea)) / ea))
                            trust = max(0.0, min(1.0, (ea - 0.20) / 0.45))
                            nr = inv_r * trust + fr * (1.0 - trust)
                            ng = inv_g * trust + fg_ * (1.0 - trust)
                            nb = inv_b * trust + fb * (1.0 - trust)
                        else:
                            nr, ng, nb = fr, fg_, fb
                        na = ea * a
                    else:
                        nr, ng, nb, na = r, g, b, a
                else:
                    md = max(tile_w[0] - r, tile_w[1] - g, tile_w[2] - b, 0.0)
                    ea = max(0.0, min(1.0, md / 0.65))
                    nr, ng, nb, na = r, g, b, ea * a
                if na > 0.004:
                    fp[x, y] = (
                        int(max(0.0, min(1.0, nr)) * 255 + 0.5),
                        int(max(0.0, min(1.0, ng)) * 255 + 0.5),
                        int(max(0.0, min(1.0, nb)) * 255 + 0.5),
                        int(max(0.0, min(1.0, na)) * 255 + 0.5),
                    )
            else:
                fp[x, y] = cp[x, y]

    # Tightly crop strictly over solid foreground pixels (alpha >= 64) to ignore fringe dust
    fpx = fg.load()
    fmin_x, fmin_y = sz, sz
    fmax_x, fmax_y = -1, -1
    for y in range(sz):
        for x in range(sz):
            if fpx[x, y][3] >= 64:
                if x < fmin_x: fmin_x = x
                if y < fmin_y: fmin_y = y
                if x > fmax_x: fmax_x = x
                if y > fmax_y: fmax_y = y
    if fmax_x >= fmin_x:
        # Include 1px safety pad for anti-aliased fringe without shifting bbox scale noticeably
        cx0 = max(0, fmin_x - 1)
        cy0 = max(0, fmin_y - 1)
        cx1 = min(sz, fmax_x + 2)
        cy1 = min(sz, fmax_y + 2)
        fbw = fmax_x - fmin_x + 1
        fbh = fmax_y - fmin_y + 1
        max_dim = max(fbw, fbh)
        target_inner = 166 if is_mono_dark else 186
        if max_dim > 0:
            fg_crop = fg.crop((cx0, cy0, cx1, cy1))
            scale = target_inner / max_dim
            new_w = max(1, int(round((cx1 - cx0) * scale)))
            new_h = max(1, int(round((cy1 - cy0) * scale)))
            fg_resized = fg_crop.resize((new_w, new_h), Image.Resampling.LANCZOS)
            fg = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
            ox = (sz - new_w) // 2
            oy = (sz - new_h) // 2
            fg.paste(fg_resized, (ox, oy))

    # Build Apple macOS Dark Mode obsidian-graphite squircle tile
    tile = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    tp = tile.load()
    soft_backlight = name in SOFT_BACKLIGHT_ICONS
    for y in range(sz):
        grad_t = max(0.0, min(1.0, (y - (center - half)) / (half * 2.0)))
        # #30333B -> #17191F
        base_r = (0x30 / 255.0) * (1.0 - grad_t) + (0x17 / 255.0) * grad_t
        base_g = (0x33 / 255.0) * (1.0 - grad_t) + (0x19 / 255.0) * grad_t
        base_b = (0x3B / 255.0) * (1.0 - grad_t) + (0x1F / 255.0) * grad_t
        dy = (y - center) / half
        for x in range(sz):
            idx = y * sz + x
            ma = mask[idx]
            if ma <= 0.001:
                continue
            r, g, b = base_r, base_g, base_b
            if soft_backlight:
                dx = (x - center) / half
                rad2 = dx * dx + dy * dy
                glow = 0.13 * math.exp(-rad2 * 3.0)
                r += glow
                g += glow
                b += glow * 1.08

            # Subtle 1px inner specular glass rim (stronger at top like macOS Dark Mode icons)
            spx = sdf[idx]
            if 0.0 < spx < 3.6:
                rim = math.sin(math.pi * spx / 3.6)
                ra = rim * (0.20 * (1.0 - grad_t) + 0.06)
                r = r * (1.0 - ra) + ra
                g = g * (1.0 - ra) + ra
                b = b * (1.0 - ra) + ra

            tp[x, y] = (
                int(max(0.0, min(1.0, r)) * 255 + 0.5),
                int(max(0.0, min(1.0, g)) * 255 + 0.5),
                int(max(0.0, min(1.0, b)) * 255 + 0.5),
                int(max(0.0, min(1.0, ma)) * 255 + 0.5),
            )

    # Subtle downward drop shadow of the foreground logo onto the dark tile
    alpha_ch = fg.split()[3]
    shadow_alpha = alpha_ch.filter(ImageFilter.GaussianBlur(radius=6.0))
    shadow = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    shadow.putalpha(shadow_alpha.point(lambda a: int(a * 0.42)))
    shadow_shifted = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    shadow_shifted.paste(shadow, (0, 5))

    # Composite shadow + foreground clipped to tile alpha mask
    comp = Image.alpha_composite(tile, shadow_shifted)
    comp = Image.alpha_composite(comp, fg)

    # Apply final squircle alpha mask cleanly
    cp_out = comp.load()
    for y in range(sz):
        for x in range(sz):
            idx = y * sz + x
            ma = mask[idx]
            if ma <= 0.001:
                cp_out[x, y] = (0, 0, 0, 0)
            elif ma < 0.999:
                r, g, b, a = cp_out[x, y]
                cp_out[x, y] = (r, g, b, int(a * ma + 0.5))

    comp.save(dst_path)


def make_contact_sheet(preview_path: Path):
    cols = 5
    rows = 2
    cell = 112
    pad = 16
    w = cols * cell + (cols + 1) * pad
    h = rows * (cell + 26) + (rows + 1) * pad
    sheet = Image.new("RGBA", (w, h), (28, 30, 36, 255))
    draw = ImageDraw.Draw(sheet)

    for i, name in enumerate(LIGHT_TILE_ICONS):
        col = i % cols
        row = i // cols
        x = pad + col * (cell + pad)
        y = pad + row * (cell + 26 + pad)
        p = DARK_DIR / f"{name}.png"
        if p.exists():
            icon = Image.open(p).convert("RGBA").resize((cell, cell), Image.Resampling.LANCZOS)
            sheet.alpha_composite(icon, (x, y))
        draw.text((x + 6, y + cell + 4), name, fill=(220, 224, 232, 255))

    sheet.save(preview_path)


def main():
    DARK_DIR.mkdir(parents=True, exist_ok=True)
    for name in LIGHT_TILE_ICONS:
        src = APPS_DIR / f"{name}.png"
        if not src.exists():
            print(f"SKIP missing: {src}")
            continue
        dst = DARK_DIR / f"{name}.png"
        convert_to_dark(name, src, dst)
        print(f"OK {name}.png -> apps-dark/{name}.png ({dst.stat().st_size} B)")

    preview = Path(os.environ.get("PREVIEW_OUT", ""))
    if preview and str(preview) != ".":
        preview.parent.mkdir(parents=True, exist_ok=True)
        make_contact_sheet(preview)
        print(f"PREVIEW={preview}")


if __name__ == "__main__":
    main()
