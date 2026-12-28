"""HyperGlass <-> Acrylic switch stress check (repro for "HyperGlass stays black").

Launches a standalone MacActivityMonitor (or MacTerminal) over a bright green
backdrop, keeps it INACTIVE (the user's hgFreezeUnfocused=1 Frozen path) or
active, flips backdropMode 1<->2 N times through theme_gradient.ini + the
theme-changed message, and after each switch to HyperGlass checks pixels:
HyperGlass must show the (blurred) green through the window, not black.
Also samples handles / GDI / USER / private bytes / threads per cycle.

The user's theme_gradient.ini is restored and the test app is closed at exit.

  python tools/hg_switch_stress.py [--exe build/MacActivityMonitor.exe]
                                   [--cycles 20] [--active] [--settle 1.5]
"""
import argparse, ctypes, os, subprocess, sys, time
from ctypes import wintypes as wt
import tkinter as tk
from PIL import ImageGrab
import psutil

u32 = ctypes.WinDLL("user32", use_last_error=True)
k32 = ctypes.WinDLL("kernel32", use_last_error=True)
u32.FindWindowW.restype = wt.HWND
u32.FindWindowW.argtypes = [wt.LPCWSTR, wt.LPCWSTR]
u32.SetWindowPos.argtypes = [wt.HWND, wt.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wt.UINT]
u32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
u32.GetWindowRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
u32.GetForegroundWindow.restype = wt.HWND
u32.WindowFromPoint.restype = wt.HWND
u32.WindowFromPoint.argtypes = [wt.POINT]
u32.GetAncestor.restype = wt.HWND
u32.GetAncestor.argtypes = [wt.HWND, wt.UINT]
u32.FindWindowExW.restype = wt.HWND
u32.FindWindowExW.argtypes = [wt.HWND, wt.HWND, wt.LPCWSTR, wt.LPCWSTR]
u32.ShowWindow.argtypes = [wt.HWND, ctypes.c_int]
u32.SetForegroundWindow.argtypes = [wt.HWND]
u32.SetProcessDPIAware()

INI = os.path.join(os.environ["LOCALAPPDATA"], "MacIslandDock", "theme_gradient.ini")
MSG = u32.RegisterWindowMessageW("MacIslandDock_GradientThemeChanged")
HWND_TOP, SWP_NOACTIVATE, SWP_SHOWWINDOW = 0, 0x10, 0x40


def set_mode(text, mode):
    lines = [l for l in text.splitlines() if not l.startswith("backdropMode=")]
    lines.append(f"backdropMode={mode}")
    with open(INI, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


def find_hwnd(pid):
    """Main window of OUR process (never a window the user already had open)."""
    found = []
    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def cb(h, _):
        p, r = wt.DWORD(), wt.RECT()
        u32.GetWindowThreadProcessId(wt.HWND(h), ctypes.byref(p))
        if p.value == pid and u32.IsWindowVisible(wt.HWND(h)):
            buf = ctypes.create_unicode_buffer(256)
            u32.GetClassNameW(wt.HWND(h), buf, 256)
            u32.GetWindowRect(h, ctypes.byref(r))
            if "Underlay" not in buf.value and r.right - r.left > 300 and r.bottom - r.top > 200:
                found.append(h)
                return False
        return True
    u32.EnumWindows(cb, 0)
    return found[0] if found else None


def find_underlay(pid):
    h = None
    while True:
        h = u32.FindWindowExW(None, h, "MacIslandDock_HyperGlassUnderlay", None)
        if not h:
            return None
        p = wt.DWORD()
        u32.GetWindowThreadProcessId(wt.HWND(h), ctypes.byref(p))
        if p.value == pid:
            return h


def counters(proc):
    h = k32.OpenProcess(0x1000, False, proc.pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    gdi, user = u32.GetGuiResources(h, 0), u32.GetGuiResources(h, 1)
    k32.CloseHandle(h)
    mi = proc.memory_full_info() if hasattr(proc, "memory_full_info") else proc.memory_info()
    return dict(handles=proc.num_handles(), gdi=gdi, user=user, threads=proc.num_threads(),
                privMB=round(getattr(mi, "private", mi.vms) / 2**20, 1))


def glass_score(hwnd, dump=None):
    """Mean (G - max(R,B)) over the window's outer frame band: green shows through glass."""
    r = wt.RECT()
    u32.GetWindowRect(hwnd, ctypes.byref(r))
    img = ImageGrab.grab(bbox=(r.left, r.top, r.right, r.bottom), all_screens=True).convert("RGB")
    if dump:
        img.save(dump)
    w, h = img.size
    px = img.load()
    vals, lum = [], []
    for y in range(20, h - 20, 7):  # 4..9 px inside left/right edges = frame inset, pure glass
        for x in list(range(4, 10)) + list(range(w - 10, w - 4)):
            R, G, B = px[x, y]
            vals.append(G - max(R, B))
            lum.append((R + G + B) / 3)
    return sum(vals) / len(vals), sum(lum) / len(lum)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=os.path.join(os.path.dirname(__file__), "..", "build", "MacActivityMonitor.exe"))
    ap.add_argument("--cycles", type=int, default=20)
    ap.add_argument("--settle", type=float, default=1.5, help="seconds after switching to HyperGlass")
    ap.add_argument("--acrylic-hold", type=float, default=0.6)
    ap.add_argument("--active", action="store_true", help="keep the app focused (Front path)")
    ap.add_argument("--from", dest="frm", type=int, default=1, help="mode to switch from: 1=Acrylic, 0=Opaque")
    ap.add_argument("--to", type=int, default=2, help="control run: use 1 (Acrylic) with --from 0 to sample handles without HyperGlass")
    ap.add_argument("--burst", type=int, default=0, help="rapid flips (60 ms apart) before each check")
    ap.add_argument("--dump", default="", help="save each HyperGlass screenshot as <prefix>_<n>.png")
    a = ap.parse_args()

    original_bytes = open(INI, "rb").read()
    original = original_bytes.decode("utf-8")
    proc = focus = None
    root = tk.Tk()
    try:
        root.overrideredirect(True)
        root.geometry("1200x860+60+60")
        root.configure(bg="#00ff40")
        focus = tk.Tk()  # separate Tk root: an owned Toplevel would drag the green window above the app
        focus.geometry("220x120+1400+60")
        root.update(); focus.update()
        green = u32.GetAncestor(wt.HWND(root.winfo_id()), 2)

        set_mode(original, a.frm)
        proc = psutil.Popen([os.path.abspath(a.exe)])
        hwnd = None
        for _ in range(100):
            time.sleep(0.1)
            root.update()
            hwnd = find_hwnd(proc.pid)
            if hwnd:
                break
        if not hwnd:
            print("app window not found"); return 2
        time.sleep(1.0)
        u32.SetWindowPos(hwnd, HWND_TOP, 160, 140, 900, 640, SWP_SHOWWINDOW | (0 if a.active else SWP_NOACTIVATE))
        # Real input: click the helper (we become foreground), hand foreground to the app
        # (WM_ACTIVATE -> Front); for the inactive test click the helper again so the app gets
        # WA_INACTIVE -> GlassCare::Frozen (hgFreezeUnfocused=1, the user's setting).
        pt = wt.POINT(); u32.GetCursorPos(ctypes.byref(pt))
        def click_helper():
            u32.SetCursorPos(1400 + 110, 60 + 60)
            u32.mouse_event(2, 0, 0, 0, 0); u32.mouse_event(4, 0, 0, 0, 0)
            time.sleep(0.3); root.update(); focus.update()
        click_helper()
        u32.SetForegroundWindow(hwnd)
        time.sleep(0.3); root.update()
        print("app activated:", u32.GetForegroundWindow() == hwnd)
        if not a.active:
            click_helper()
            print("app deactivated:", u32.GetForegroundWindow() != hwnd)
        u32.SetCursorPos(pt.x, pt.y)
        root.update(); time.sleep(0.5)

        bg = ImageGrab.grab(bbox=(100, 100, 101, 101), all_screens=True).getpixel((0, 0))
        print("backdrop pixel (must be green):", bg)
        fails = skips = 0
        base = c = counters(proc)
        print("baseline", base)
        for i in range(a.cycles):
            for k in range(a.burst):  # rapid flips, landing on HyperGlass below
                set_mode(original, a.to if k % 2 == 0 else a.frm); u32.PostMessageW(hwnd, MSG, 0, 0)
                time.sleep(0.06)
            set_mode(original, a.to); u32.PostMessageW(hwnd, MSG, 0, 0)
            t0 = time.time()
            while time.time() - t0 < a.settle:
                root.update(); time.sleep(0.02)
            # Keep the green backdrop directly under the app (other windows may have come up).
            u32.SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, 0x1 | 0x2 | SWP_NOACTIVATE)
            ul = find_underlay(proc.pid)  # ours, not the running Dock's
            u32.SetWindowPos(green, ul or hwnd, 0, 0, 0, 0, 0x1 | 0x2 | SWP_NOACTIVATE)
            time.sleep(0.25)
            fg = u32.GetForegroundWindow()
            top = u32.GetAncestor(u32.WindowFromPoint(wt.POINT(160 + 6, 140 + 300)), 2)
            if top != hwnd:
                buf = ctypes.create_unicode_buffer(256); u32.GetClassNameW(top, buf, 256)
                print("  probe point is on", top, buf.value, "not the app window (z-order broken), skipping check")
                skips += 1
                continue
            g, lum = glass_score(hwnd, a.dump and f"{a.dump}_{i+1}.png")
            # Same probe with the underlay hidden = what shows through the app window itself.
            g_raw = None
            if ul:
                u32.ShowWindow(ul, 0); time.sleep(0.25)
                g_raw, _ = glass_score(hwnd)
                u32.ShowWindow(ul, 4); time.sleep(0.1)
            # PASS = app window is see-through (raw green visible) AND the underlay painted glass on it.
            ok = g_raw is not None and g_raw > 40 and g < g_raw - 10
            fails += not ok
            set_mode(original, a.frm); u32.PostMessageW(hwnd, MSG, 0, 0)
            t0 = time.time()
            while time.time() - t0 < a.acrylic_hold:
                root.update(); time.sleep(0.02)
            c = counters(proc)
            print(f"cycle {i+1:3d} HG glass={g:6.1f} raw={g_raw if g_raw is None else round(g_raw, 1)} lum={lum:6.1f} {'OK ' if ok else 'FAIL'} "
                  f"appActive={fg == hwnd} {c}", flush=True)
        print(f"RESULT fails={fails}/{a.cycles} skipped={skips} delta=" +
              str({k: round(c[k] - base[k], 1) for k in base}))
        return 1 if fails or skips == a.cycles else 0
    finally:
        with open(INI, "wb") as f:
            f.write(original_bytes)
        if proc and proc.is_running():
            proc.kill()
        for w in (focus, root):
            try:
                if w is None:
                    continue
                w.destroy()
            except Exception:
                pass


if __name__ == "__main__":
    sys.exit(main())
