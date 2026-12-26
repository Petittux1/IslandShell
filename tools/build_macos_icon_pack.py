"""Build lightweight 256x256 RGBA PNG macOS icon pack for IslandShell.

Sources (must be placed in the provided --sources directory, outside the repo):
  - vinceliuice/WhiteSur-icon-theme (GPL-3.0)
  - sameerasw/mac-icons (CC0 / open-source folder icons)

Uses headless Microsoft Edge Chromium to render WhiteSur SVGs with full gradient,
filter, shadow, and clipPath fidelity (unlike pymupdf which drops SVG gradients).
Uses Pillow (PIL) for sheet slicing and PNG optimization.

Usage:
  python tools/build_macos_icon_pack.py --sources <dir> --out assets/icons/macos
"""

import argparse
import base64
import math
import os
import subprocess
import sys
import tempfile
from PIL import Image

TARGET = 256
GRID_COLS = 8


def find_edge() -> str | None:
    candidates = [
        r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
        r"C:\Program Files\Microsoft\Edge\Application\msedge.exe",
        r"C:\Program Files\Google\Chrome\Application\chrome.exe",
        r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe",
    ]
    for c in candidates:
        if os.path.isfile(c):
            return c
    return None


def normalize_png(src_path: str, out_path: str, size: int = TARGET) -> bool:
    try:
        img = Image.open(src_path).convert("RGBA")
        if img.size != (size, size):
            img.thumbnail((size, size), Image.Resampling.LANCZOS)
            canvas = Image.new("RGBA", (size, size), (0, 0, 0, 0))
            ox = (size - img.width) // 2
            oy = (size - img.height) // 2
            canvas.paste(img, (ox, oy), img)
            img = canvas
        os.makedirs(os.path.dirname(out_path), exist_ok=True)
        img.save(out_path, format="PNG", optimize=True)
        return True
    except Exception as e:
        print(f"WARN png fail {src_path}: {e}", file=sys.stderr)
        return False


def render_svgs_via_chromium(edge_exe: str, items: list[tuple[str, str]], preview_out: str | None = None) -> int:
    """Render list of (svg_path, out_png_path) in one headless Chromium screenshot."""
    if not items:
        return 0
    rows = math.ceil(len(items) / GRID_COLS)
    sheet_w = GRID_COLS * TARGET
    sheet_h = rows * TARGET

    cells = []
    for svg_path, _ in items:
        with open(svg_path, "rb") as f:
            b64 = base64.b64encode(f.read()).decode("ascii")
        cells.append(
            f'<div class="c"><img src="data:image/svg+xml;base64,{b64}" '
            f'width="{TARGET}" height="{TARGET}"></div>'
        )

    html = (
        "<!doctype html><html><head><meta charset='utf-8'><style>"
        "html,body{margin:0;padding:0;background:transparent;overflow:hidden;}"
        f"#g{{display:grid;grid-template-columns:repeat({GRID_COLS},{TARGET}px);"
        f"grid-auto-rows:{TARGET}px;width:{sheet_w}px;height:{sheet_h}px;background:transparent;}}"
        f".c{{width:{TARGET}px;height:{TARGET}px;display:flex;align-items:center;"
        "justify-content:center;background:transparent;overflow:hidden;}"
        f".c img{{width:{TARGET}px;height:{TARGET}px;object-fit:contain;display:block;}}"
        f"</style></head><body><div id='g'>{''.join(cells)}</div></body></html>"
    )

    with tempfile.TemporaryDirectory(prefix="islandshell_icons_") as tmpdir:
        html_path = os.path.join(tmpdir, "sheet.html")
        sheet_png = os.path.join(tmpdir, "sheet.png")
        with open(html_path, "w", encoding="utf-8") as f:
            f.write(html)
        file_url = "file:///" + html_path.replace("\\", "/")
        cmd = [
            edge_exe,
            "--headless=new",
            "--disable-gpu",
            "--hide-scrollbars",
            "--force-device-scale-factor=1",
            "--default-background-color=00000000",
            f"--user-data-dir={os.path.join(tmpdir, 'profile')}",
            f"--window-size={sheet_w},{sheet_h}",
            f"--screenshot={sheet_png}",
            file_url,
        ]
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
        if not os.path.isfile(sheet_png):
            print(f"ERROR Chromium screenshot failed (rc={res.returncode}): {res.stderr}", file=sys.stderr)
            return 0

        sheet = Image.open(sheet_png).convert("RGBA")
        if sheet.width < sheet_w or sheet.height < sheet_h:
            print(f"WARN sheet smaller than expected: {sheet.size} vs ({sheet_w},{sheet_h})", file=sys.stderr)

        ok = 0
        for idx, (_, out_path) in enumerate(items):
            r = idx // GRID_COLS
            c = idx % GRID_COLS
            box = (c * TARGET, r * TARGET, (c + 1) * TARGET, (r + 1) * TARGET)
            tile = sheet.crop(box)
            if tile.size != (TARGET, TARGET):
                tile = tile.resize((TARGET, TARGET), Image.Resampling.LANCZOS)
            os.makedirs(os.path.dirname(out_path), exist_ok=True)
            tile.save(out_path, format="PNG", optimize=True)
            ok += 1

        if preview_out:
            os.makedirs(os.path.dirname(preview_out), exist_ok=True)
            # Composite onto a dark graphite background so transparency & white icons are clearly visible
            bg = Image.new("RGBA", sheet.size, (32, 34, 42, 255))
            comp = Image.alpha_composite(bg, sheet)
            pw = min(1400, comp.width)
            ph = max(1, int(comp.height * (pw / comp.width)))
            comp.resize((pw, ph), Image.Resampling.LANCZOS).save(preview_out, format="PNG")
        return ok


def pick_first(root: str, candidates: list[str]) -> str | None:
    for rel in candidates:
        p = os.path.join(root, rel)
        if os.path.isfile(p):
            return p
    return None


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--sources", required=True)
    ap.add_argument("--out", default=os.path.join("assets", "icons", "macos"))
    ap.add_argument("--preview", default=None)
    args = ap.parse_args()

    edge_exe = find_edge()
    if not edge_exe:
        print("ERROR: Could not locate Microsoft Edge or Chrome for high-fidelity SVG rendering.", file=sys.stderr)
        return 1

    ws = os.path.join(args.sources, "WhiteSur-icon-theme", "src")
    mi = os.path.join(args.sources, "mac-icons")

    SPECS = [
        # --- PLACES (folders, drives, trash) ---
        ("places", "folder", [
            (mi, ["folder-icons/folder.png"]),
            (ws, ["places/scalable/folder.svg"]),
        ]),
        ("places", "folder-desktop", [
            (mi, ["folder-icons/desktop.png"]),
            (ws, ["places/scalable/user-desktop.svg"]),
        ]),
        ("places", "folder-downloads", [
            (mi, ["folder-icons/downloads.png"]),
            (ws, ["places/scalable/folder-download.svg"]),
        ]),
        ("places", "folder-documents", [
            (mi, ["folder-icons/docs.png"]),
            (ws, ["places/scalable/folder-documents.svg"]),
        ]),
        ("places", "folder-pictures", [
            (mi, ["folder-icons/pictures.png"]),
            (ws, ["places/scalable/folder-images.svg"]),
        ]),
        ("places", "folder-music", [
            (mi, ["folder-icons/music.png"]),
            (ws, ["places/scalable/folder-music.svg"]),
        ]),
        ("places", "folder-videos", [
            (ws, ["places/scalable/folder-videos.svg"]),
        ]),
        ("places", "folder-cloud", [
            (ws, ["places/scalable/folder-cloud.svg"]),
            (mi, ["folder-icons/google-drive.png"]),
        ]),
        ("places", "folder-code", [
            (ws, ["places/scalable/folder-code.svg"]),
            (mi, ["folder-icons/git.png"]),
        ]),
        ("places", "drive", [
            (ws, ["devices/scalable/drive-harddisk.svg", "devices/scalable/drive-harddisk-root.svg"]),
        ]),
        ("places", "trash-empty", [
            (ws, ["places/scalable/user-trash.svg"]),
        ]),
        ("places", "trash-full", [
            (ws, ["places/scalable/user-trash-full.svg"]),
        ]),

        # --- MIMETYPES ---
        ("mimetypes", "generic", [(ws, ["mimes/scalable/application-blank.svg"])]),
        ("mimetypes", "text", [(ws, ["mimes/scalable/text-x-generic.svg"])]),
        ("mimetypes", "markdown", [(ws, ["mimes/scalable/text-markdown.svg", "mimes/scalable/text-x-generic.svg"])]),
        ("mimetypes", "pdf", [(ws, ["mimes/scalable/application-pdf.svg"])]),
        ("mimetypes", "word", [(ws, ["mimes/scalable/application-vnd.ms-word.svg", "mimes/scalable/x-office-document.svg"])]),
        ("mimetypes", "excel", [(ws, ["mimes/scalable/application-vnd.ms-excel.svg", "mimes/scalable/x-office-spreadsheet.svg"])]),
        ("mimetypes", "powerpoint", [(ws, ["mimes/scalable/application-vnd.ms-powerpoint.svg", "mimes/scalable/x-office-presentation.svg"])]),
        ("mimetypes", "archive", [(ws, ["mimes/scalable/application-x-zip.svg", "mimes/scalable/package-x-generic.svg"])]),
        ("mimetypes", "audio", [(ws, ["mimes/scalable/audio-x-generic.svg", "mimes/scalable/application-audio.svg"])]),
        ("mimetypes", "video", [(ws, ["mimes/scalable/video-x-generic.svg"])]),
        ("mimetypes", "image", [(ws, ["mimes/scalable/image-x-generic.svg", "mimes/scalable/application-image-jpg.svg"])]),
        ("mimetypes", "code", [(ws, ["mimes/scalable/text-x-script.svg", "mimes/scalable/text-x-generic.svg"])]),
        ("mimetypes", "json", [(ws, ["mimes/scalable/application-json.svg", "mimes/scalable/text-x-generic.svg"])]),
        ("mimetypes", "xml", [(ws, ["mimes/scalable/text-xml.svg", "mimes/scalable/text-x-generic.svg"])]),
        ("mimetypes", "html", [(ws, ["mimes/scalable/text-html.svg"])]),
        ("mimetypes", "css", [(ws, ["mimes/scalable/text-css.svg"])]),
        ("mimetypes", "python", [(ws, ["mimes/scalable/text-x-python.svg"])]),
        ("mimetypes", "cpp", [(ws, ["mimes/scalable/text-x-cpp.svg", "mimes/scalable/text-x-c++hdr.svg"])]),
        ("mimetypes", "exe", [(ws, ["mimes/scalable/application-x-ms-dos-executable.svg", "mimes/scalable/application-x-executable.svg"])]),
        ("mimetypes", "iso", [(ws, ["mimes/scalable/application-vnd.efi.iso.svg", "mimes/scalable/application-x-cd-image.svg"])]),
        ("mimetypes", "font", [(ws, ["mimes/scalable/font-x-generic.svg"])]),

        # --- APPS (Dock + Desktop shortcuts) ---
        ("apps", "finder", [(ws, ["apps/scalable/file-manager.svg"])]),
        ("apps", "activity-monitor", [(ws, ["apps/scalable/utilities-system-monitor.svg"])]),
        ("apps", "settings", [(ws, ["apps/scalable/preferences-system.svg"])]),
        ("apps", "terminal", [(ws, ["apps/scalable/terminal.svg"])]),
        ("apps", "powershell", [(ws, ["apps/scalable/terminal.svg"])]),
        ("apps", "chrome", [(ws, ["apps/scalable/google-chrome.svg"])]),
        ("apps", "edge", [(ws, ["apps/scalable/microsoft-edge.svg"])]),
        ("apps", "firefox", [(ws, ["apps/scalable/firefox.svg"])]),
        ("apps", "brave", [(ws, ["apps/scalable/brave.svg"])]),
        ("apps", "zen", [(ws, ["apps/scalable/zen-browser.svg", "apps/scalable/zen_browser.svg"])]),
        ("apps", "vscode", [(ws, ["apps/scalable/visual-studio-code.svg"])]),
        ("apps", "discord", [(ws, ["apps/scalable/discord.svg"])]),
        ("apps", "steam", [(ws, ["apps/scalable/steam.svg"])]),
        ("apps", "spotify", [(ws, ["apps/scalable/spotify-client.svg"])]),
        ("apps", "telegram", [(ws, ["apps/scalable/telegram.svg"])]),
        ("apps", "wechat", [(ws, ["apps/scalable/wechat.svg"])]),
        ("apps", "qq", [(ws, ["apps/scalable/qq.svg"])]),
        ("apps", "vlc", [(ws, ["apps/scalable/vlc.svg"])]),
        ("apps", "notion", [(ws, ["apps/scalable/notion.svg"])]),
        ("apps", "obsidian", [(ws, ["apps/scalable/obsidian.svg"])]),
        ("apps", "word", [(ws, ["apps/scalable/ms-word.svg"])]),
        ("apps", "excel", [(ws, ["apps/scalable/ms-excel.svg"])]),
        ("apps", "powerpoint", [(ws, ["apps/scalable/ms-powerpoint.svg"])]),
        ("apps", "blender", [(ws, ["apps/scalable/blender.svg"])]),
        ("apps", "obs", [(ws, ["apps/scalable/obs.svg"])]),
        ("apps", "qbittorrent", [(ws, ["apps/scalable/qbittorrent.svg"])]),
        ("apps", "github", [(ws, ["apps/scalable/github-desktop.svg"])]),
        ("apps", "notepad", [(ws, ["apps/scalable/accessories-text-editor.svg", "apps/scalable/text-editor.svg"])]),
        ("apps", "calculator", [(ws, ["apps/scalable/calc.svg"])]),
        ("apps", "mail", [(ws, ["apps/scalable/internet-mail.svg"])]),
        ("apps", "slack", [(ws, ["apps/scalable/slack.svg"])]),
        ("apps", "zoom", [(ws, ["apps/scalable/Zoom.svg"])]),
    ]

    svg_items: list[tuple[str, str]] = []
    ok_count = 0
    missing = []
    for cat, name, attempts in SPECS:
        out_path = os.path.join(args.out, cat, f"{name}.png")
        src = None
        for root, rels in attempts:
            if not os.path.isdir(root):
                continue
            cand = pick_first(root, rels)
            if cand:
                src = cand
                break
        if not src:
            missing.append(f"{cat}/{name}")
            continue
        if src.lower().endswith(".svg"):
            svg_items.append((src, out_path))
        else:
            if normalize_png(src, out_path):
                ok_count += 1
            else:
                missing.append(f"{cat}/{name}")

    ok_count += render_svgs_via_chromium(edge_exe, svg_items, preview_out=args.preview)

    total_bytes = 0
    png_count = 0
    for dp, _, fns in os.walk(args.out):
        for fn in fns:
            if fn.lower().endswith(".png"):
                fp = os.path.join(dp, fn)
                total_bytes += os.path.getsize(fp)
                im = Image.open(fp)
                assert im.size == (TARGET, TARGET) and im.mode == "RGBA", f"Bad PNG: {fp} {im.size} {im.mode}"
                png_count += 1

    print(f"BUILT_ICONS={ok_count} VERIFIED_PNGS={png_count} TOTAL_MB={total_bytes / (1024*1024):.2f}")
    if missing:
        print("MISSING:", ", ".join(missing))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
