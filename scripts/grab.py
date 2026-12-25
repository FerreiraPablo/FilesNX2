"""Screenshot the Hagibis Capture Viewer window to a PNG file."""
import sys, time
import win32gui
from PIL import ImageGrab

def find_window():
    hits = []
    def cb(hwnd, _):
        try:
            title = win32gui.GetWindowText(hwnd)
        except Exception:
            return
        # strict: must be the Hagibis Capture Viewer itself
        if title.startswith("Capture Viewer") and "Hagibis" in title:
            hits.append((hwnd, title))
    win32gui.EnumWindows(cb, None)
    return hits

def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "screenshots/grab.png"
    wins = find_window()
    if not wins:
        print("No Capture Viewer window found")
        sys.exit(1)
    hwnd, title = wins[0]
    # restore if minimized (minimized windows render nothing)
    placement = win32gui.GetWindowPlacement(hwnd)
    if placement[1] == 2:  # SW_SHOWMINIMIZED
        win32gui.ShowWindow(hwnd, 9)  # SW_RESTORE
        time.sleep(0.6)
    try:
        win32gui.SetForegroundWindow(hwnd)
        win32gui.BringWindowToTop(hwnd)
        # force topmost briefly so overlapping app windows don't cover the capture
        win32gui.SetWindowPos(hwnd, -1, 0, 0, 0, 0, 0x0001 | 0x0002)  # HWND_TOPMOST, NOMOVE|NOSIZE
    except Exception:
        pass
    time.sleep(0.35)
    # Grab only the client area (excludes title bar / viewer chrome overlay)
    crect = win32gui.GetClientRect(hwnd)
    origin = win32gui.ClientToScreen(hwnd, (0, 0))
    rect = (origin[0], origin[1], origin[0] + crect[2] - crect[0], origin[1] + crect[3] - crect[1])
    img = ImageGrab.grab(bbox=rect)
    try:
        win32gui.SetWindowPos(hwnd, -2, 0, 0, 0, 0, 0x0001 | 0x0002)  # HWND_NOTOPMOST
    except Exception:
        pass
    img.save(out)
    print(f"saved {out} from '{title}' rect={rect} size={img.size}")

if __name__ == "__main__":
    main()
