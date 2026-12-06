"""Capture the PCSX2 (or PPSSPP) game window to a PNG, GPU-safe.

Uses PrintWindow(PW_RENDERFULLCONTENT) so it works even when the window is
behind others; falls back to a screen grab of the window rect.

usage: python capture.py out.png [--emu pcsx2|ppsspp] [--crop-render]
"""
import argparse
import ctypes
import ctypes.wintypes as wt
import sys

from PIL import Image, ImageGrab

user32 = ctypes.windll.user32
gdi32 = ctypes.windll.gdi32
user32.SetProcessDPIAware()

TITLES = {"pcsx2": "Persona 3 FES", "ppsspp": "PPSSPP"}


def find_window(substr):
    found = []

    @ctypes.WINFUNCTYPE(ctypes.c_bool, wt.HWND, wt.LPARAM)
    def cb(hwnd, _):
        if user32.IsWindowVisible(hwnd):
            n = user32.GetWindowTextLengthW(hwnd)
            buf = ctypes.create_unicode_buffer(n + 1)
            user32.GetWindowTextW(hwnd, buf, n + 1)
            if substr.lower() in buf.value.lower():
                found.append((hwnd, buf.value))
        return True

    user32.EnumWindows(cb, 0)
    # other windows (terminals, editors) can contain the game name in their title:
    # prefer the emulators' own window titles
    def rank(item):
        t = item[1]
        if t.startswith("Shin Megami Tensei") or t.startswith("PPSSPP"):
            return 0
        return 1
    found.sort(key=rank)
    return found


def grab(hwnd):
    rect = wt.RECT()
    user32.GetClientRect(hwnd, ctypes.byref(rect))
    w, h = rect.right, rect.bottom
    hdc = user32.GetDC(hwnd)
    mdc = gdi32.CreateCompatibleDC(hdc)
    bmp = gdi32.CreateCompatibleBitmap(hdc, w, h)
    gdi32.SelectObject(mdc, bmp)
    ok = user32.PrintWindow(hwnd, mdc, 1 | 2)  # PW_CLIENTONLY | PW_RENDERFULLCONTENT

    class BITMAPINFOHEADER(ctypes.Structure):
        _fields_ = [("biSize", wt.DWORD), ("biWidth", wt.LONG), ("biHeight", wt.LONG),
                    ("biPlanes", wt.WORD), ("biBitCount", wt.WORD), ("biCompression", wt.DWORD),
                    ("biSizeImage", wt.DWORD), ("biXPelsPerMeter", wt.LONG),
                    ("biYPelsPerMeter", wt.LONG), ("biClrUsed", wt.DWORD), ("biClrImportant", wt.DWORD)]

    bih = BITMAPINFOHEADER(ctypes.sizeof(BITMAPINFOHEADER), w, -h, 1, 32, 0, 0, 0, 0, 0, 0)
    buf = ctypes.create_string_buffer(w * h * 4)
    gdi32.GetDIBits(mdc, bmp, 0, h, buf, ctypes.byref(bih), 0)
    gdi32.DeleteObject(bmp)
    gdi32.DeleteDC(mdc)
    user32.ReleaseDC(hwnd, hdc)
    img = Image.frombuffer("RGB", (w, h), buf, "raw", "BGRX", 0, 1)
    if not ok or img.getextrema() == ((0, 0), (0, 0), (0, 0)):
        pt = wt.POINT(0, 0)
        user32.ClientToScreen(hwnd, ctypes.byref(pt))
        img = ImageGrab.grab((pt.x, pt.y, pt.x + w, pt.y + h), all_screens=True)
    return img


def crop_render(img, thresh=8):
    """Trim black letterbox / pillarbox bars around the rendered image."""
    gray = img.convert("L").point(lambda v: 255 if v > thresh else 0)
    box = gray.getbbox()
    return img.crop(box) if box else img


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--emu", default="pcsx2", choices=TITLES)
    ap.add_argument("--crop-render", action="store_true")
    ap.add_argument("--max-width", type=int, default=0, help="downscale for quick viewing")
    a = ap.parse_args()
    wins = find_window(TITLES[a.emu])
    if not wins:
        sys.exit("window not found for %s" % a.emu)
    hwnd, title = wins[0]
    img = grab(hwnd)
    if a.crop_render:
        img = crop_render(img)
    if a.max_width and img.width > a.max_width:
        img = img.resize((a.max_width, round(img.height * a.max_width / img.width)), Image.LANCZOS)
    img.save(a.out)
    print("%s -> %s (%dx%d)" % (title, a.out, img.width, img.height))


if __name__ == "__main__":
    main()
