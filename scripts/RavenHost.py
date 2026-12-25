"""The host operating system for the test scripts: build presets, binary names, the running engine's window, its
displays and its process CPU time (ARCH-PLAT-04). Every OS difference the smoke, live-reload and benchmark scripts
need is here, so the scripts themselves name no OS. Import it from a script in this folder.

Windows drives the window with posted messages. macOS loads MacTestDriver.m into the engine (built here on first
use) and sends it the same requests over a socket; it needs no accessibility permission. Linux uses X11/XWayland
and the XTest extension to drive the engine window.
"""

import ctypes
import ctypes.util
from dataclasses import dataclass
import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parent.parent

if sys.platform == "win32":
    SYSTEM = "windows"
elif sys.platform == "darwin":
    SYSTEM = "macos"
elif sys.platform.startswith("linux"):
    SYSTEM = "linux"
else:
    SYSTEM = sys.platform

# Debug and Release configure presets (CMakePresets.json).
PRESETS = {"windows": ("x64-debug", "x64-release"), "macos": ("macos-debug", "macos-release"),
           "linux": ("linux-debug", "linux-release")}.get(SYSTEM, ())
DEBUG, RELEASE = PRESETS or (None, None)


def trace_clock_ns():
    """Now on the clock of the engine's frame trace (std::chrono::steady_clock, RAVEN_FRAME_TRACE), so script times
    compare with the trace's start_ns and presented_ns. Windows: the performance counter, as Python's perf_counter.
    macOS: libc++ reads CLOCK_MONOTONIC_RAW, which perf_counter does not. Linux: libstdc++ reads CLOCK_MONOTONIC."""
    if SYSTEM == "macos":
        return time.clock_gettime_ns(time.CLOCK_MONOTONIC_RAW)
    if SYSTEM == "windows":
        return time.perf_counter_ns()
    return time.clock_gettime_ns(time.CLOCK_MONOTONIC)


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


def require_driver():
    check(SYSTEM in ("windows", "macos", "linux"), f"The test scripts have no window driver for {sys.platform} yet")


def executable(directory, name):
    """A program the build writes, such as RavenEngine or SamplesTool."""
    return Path(directory) / (f"{name}.exe" if SYSTEM == "windows" else name)


def game_module(name):
    """The file name of a game's reloadable module."""
    suffix = {"windows": ".dll", "macos": ".dylib", "linux": ".so"}[SYSTEM]
    return f"{name}{suffix}"


def core_library():
    """The file name of the engine library the host and modules load."""
    return {"windows": "RavenCore.dll", "macos": "libRavenCore.dylib", "linux": "libRavenCore.so"}[SYSTEM]


@dataclass(frozen=True)
class Display:
    """A display a benchmark can fill. bounds is (x, y, width, height) in the units of the host's --borderless
    option; pixels is the swapchain extent a window filling it gets; hz is the refresh rate, the maximum rate for
    adaptive panels; 0 when unknown."""
    name: str
    hz: float
    bounds: tuple
    pixels: tuple
    handle: int = 0


if SYSTEM == "windows":
    from ctypes import wintypes

    USER = ctypes.WinDLL("user32", use_last_error=True)
    KERNEL = ctypes.WinDLL("kernel32", use_last_error=True)
    KERNEL.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    KERNEL.OpenProcess.restype = wintypes.HANDLE
    KERNEL.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
    KERNEL.CloseHandle.argtypes = [wintypes.HANDLE]
    WINDOW_CALLBACK = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    USER.EnumWindows.argtypes = [WINDOW_CALLBACK, wintypes.LPARAM]
    USER.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    USER.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    USER.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    USER.GetWindowRect.argtypes = USER.GetClientRect.argtypes
    USER.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
    USER.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int,
                                 ctypes.c_int, ctypes.c_int, wintypes.UINT]
    USER.MonitorFromWindow.argtypes = (wintypes.HWND, wintypes.DWORD)
    USER.MonitorFromWindow.restype = wintypes.HMONITOR
    USER.SetProcessDpiAwarenessContext.argtypes = [ctypes.c_void_p]
    # Sizes below are physical pixels, as the swapchain sees them.
    USER.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))

    # Virtual key and scan code of each key the scripts press.
    KEYS = {"F3": (0x72, 0x3D), "F4": (0x73, 0x3E), "F7": (0x76, 0x41), "F8": (0x77, 0x42), "Space": (0x20, 0x39), "Escape": (0x1B, 0x01),
            **{letter: (ord(letter), scan) for letter, scan in (("D", 0x20), ("F", 0x21), ("H", 0x23), ("J", 0x24), ("K", 0x25),
                                                               ("L", 0x26), ("R", 0x13), ("S", 0x1F), ("W", 0x11), ("Z", 0x2C))}}
    # The modifiers mods() holds: t Control, s Shift, a Alt (Command has no Windows key), with their key and
    # their bit in a mouse message's wParam.
    MODIFIERS = {"t": ((0x11, 0x1D), 0x08), "s": ((0x10, 0x2A), 0x04), "a": ((0x12, 0x38), 0)}
    BUTTONS = {"left": (0x201, 0x202, 0x01), "right": (0x204, 0x205, 0x02)}
    USER.GetDpiForWindow.argtypes = [wintypes.HWND]
    USER.GetDpiForWindow.restype = wintypes.UINT

    def _size(window, get_rect):
        rect = wintypes.RECT()
        check(get_rect(window, ctypes.byref(rect)), "Could not read window dimensions")
        return rect.right - rect.left, rect.bottom - rect.top

    class Window:
        """The engine window, driven through its message queue."""

        def __init__(self, handle):
            self.handle = handle
            self.held = ""

        def post(self, message, flags=0, value=0):
            check(USER.PostMessageW(self.handle, message, flags, value), f"Could not post {message:#x}")

        def client_size(self):
            return _size(self.handle, USER.GetClientRect)

        def resize(self, width, height):
            ow, oh = _size(self.handle, USER.GetWindowRect)
            cw, ch = self.client_size()
            check(USER.SetWindowPos(self.handle, None, 0, 0, ow - cw + width, oh - ch + height, 0x0016),
                  "Could not resize sample")

        def key(self, name, down):
            self._key(KEYS[name], down)

        def _key(self, codes, down):
            vk, scan = codes
            # Alt goes as a system key, as Windows sends it; bit 29 says Alt is down.
            alt = "a" in self.held or vk == 0x12
            bits = 1 | (scan << 16) | (0x20000000 if alt else 0) | (0 if down else 0xC0000000)
            self.post((0x104 if down else 0x105) if alt else (0x100 if down else 0x101), vk, bits)

        def click(self, x, y, down):
            self.mouse("down" if down else "up", x, y)

        def mods(self, letters):
            check(set(letters) <= set(MODIFIERS) | {"-"}, f"Windows has no modifier among {letters!r}")
            for letter, (codes, _) in MODIFIERS.items():
                if (letter in letters) != (letter in self.held):
                    if letter in letters:
                        self.held += letter
                        self._key(codes, True)
                    else:
                        self._key(codes, False)
                        self.held = self.held.replace(letter, "")

        def mouse(self, kind, x, y, button="left"):
            down, up, bit = BUTTONS[button]
            flags = sum(MODIFIERS[letter][1] for letter in self.held)
            message = {"down": down, "up": up, "drag": 0x200, "move": 0x200}[kind]
            if kind in ("down", "drag"):
                flags |= bit
            self.post(message, flags, x | (y << 16))

        def scale(self):
            """Pixels per point (Windows' 96 DPI), times 100."""
            return round(USER.GetDpiForWindow(self.handle) * 100 / 96)

        def close(self):
            self.post(0x10)

        def fills(self, display):
            window, client = wintypes.RECT(), wintypes.RECT()
            return (USER.MonitorFromWindow(self.handle, 0) == display.handle and
                    USER.GetWindowRect(self.handle, ctypes.byref(window)) and
                    USER.GetClientRect(self.handle, ctypes.byref(client)) and
                    (window.left, window.top, client.right, client.bottom) == display.bounds)

    class Driver:
        """Finds the window of one launched engine process."""

        def environment(self, env):
            return env

        def find_window(self, process):
            result = None

            @WINDOW_CALLBACK
            def match(window, _):
                nonlocal result
                owner = wintypes.DWORD()
                USER.GetWindowThreadProcessId(window, ctypes.byref(owner))
                name = ctypes.create_unicode_buffer(80)
                if (owner.value == process.pid and USER.GetClassNameW(window, name, len(name))
                        and name.value == "RavenEngineWindow"):
                    result = window
                    return False
                return True

            USER.EnumWindows(match, 0)
            return Window(result) if result else None

        def close(self):
            pass

    def process_cpu_ns(pid):
        process = KERNEL.OpenProcess(0x1000, False, pid)
        check(process, "Could not open the benchmark process for timing")
        try:
            times = [wintypes.FILETIME() for _ in range(4)]
            check(KERNEL.GetProcessTimes(process, *(ctypes.byref(value) for value in times)),
                  "Could not read benchmark CPU time")
            return 100 * sum((value.dwHighDateTime << 32) | value.dwLowDateTime for value in times[2:])
        finally:
            KERNEL.CloseHandle(process)

    class MonitorInfo(ctypes.Structure):
        _fields_ = [("size", wintypes.DWORD), ("bounds", wintypes.RECT), ("work", wintypes.RECT),
                    ("flags", wintypes.DWORD), ("device", wintypes.WCHAR * 32)]

    def displays():
        gdi = ctypes.windll.gdi32
        gdi.CreateDCW.argtypes = (wintypes.LPCWSTR, wintypes.LPCWSTR, wintypes.LPCWSTR, wintypes.LPVOID)
        gdi.CreateDCW.restype = wintypes.HDC
        gdi.GetDeviceCaps.argtypes = (wintypes.HDC, ctypes.c_int)
        gdi.DeleteDC.argtypes = (wintypes.HDC,)
        callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HMONITOR, wintypes.HDC, ctypes.POINTER(wintypes.RECT),
                                      wintypes.LPARAM)
        USER.EnumDisplayMonitors.argtypes = (wintypes.HDC, ctypes.POINTER(wintypes.RECT), callback, wintypes.LPARAM)
        USER.GetMonitorInfoW.argtypes = (wintypes.HMONITOR, ctypes.POINTER(MonitorInfo))
        found = []

        @callback
        def collect(handle, _dc, _rect, _data):
            info = MonitorInfo()
            info.size = ctypes.sizeof(info)
            if USER.GetMonitorInfoW(handle, ctypes.byref(info)):
                dc = gdi.CreateDCW("DISPLAY", info.device, None, None)
                if dc:
                    hz = gdi.GetDeviceCaps(dc, 116)  # VREFRESH
                    gdi.DeleteDC(dc)
                    left, top, right, bottom = (info.bounds.left, info.bounds.top, info.bounds.right,
                                                info.bounds.bottom)
                    size = (right - left, bottom - top)
                    found.append(Display(info.device, hz, (left, top, *size), size, handle))
            return True

        USER.EnumDisplayMonitors(None, None, collect, 0)
        return found

elif SYSTEM == "macos":
    # Virtual key codes from Carbon's Events.h.
    KEYS = {"F3": 0x63, "F4": 0x76, "F7": 0x62, "F8": 0x64, "Space": 0x31, "Escape": 0x35, "D": 0x02, "F": 0x03, "H": 0x04, "J": 0x26, "K": 0x28,
            "L": 0x25, "R": 0x0F, "S": 0x01, "W": 0x0D, "Z": 0x06}
    DRIVER_SOURCE = ROOT / "scripts/MacTestDriver.m"

    def driver_library():
        """Builds MacTestDriver.m when it is newer than its library."""
        library = ROOT / "out/test-driver/libRavenTestDriver.dylib"
        if not library.exists() or library.stat().st_mtime < DRIVER_SOURCE.stat().st_mtime:
            library.parent.mkdir(parents=True, exist_ok=True)
            subprocess.run(["clang", "-dynamiclib", "-fobjc-arc", "-Wall", "-Wextra", "-Werror", "-framework", "AppKit",
                            "-o", str(library), str(DRIVER_SOURCE)], check=True)
        return library

    class Window:
        """The engine window, driven through MacTestDriver's socket."""

        def __init__(self, connection):
            self.connection = connection
            self.stream = connection.makefile("rw", encoding="utf-8", newline="\n")

        def request(self, *words):
            self.stream.write(" ".join(str(word) for word in words) + "\n")
            self.stream.flush()
            reply = self.stream.readline().split()
            check(reply and reply[0] == "ok", f"The test driver refused {' '.join(map(str, words))}: {reply}")
            return [int(value) for value in reply[1:]]

        def client_size(self):
            return tuple(self.request("size"))

        def resize(self, width, height):
            self.request("resize", width, height)

        def key(self, name, down):
            self.request("key", KEYS[name], int(down))

        def click(self, x, y, down):
            self.request("click", x, y, int(down))

        def mods(self, letters):
            """Holds exactly these modifiers for the keys and buttons that follow: c Command, s Shift, t Control,
            a Option; "" or "-" holds none."""
            self.request("mods", letters or "-")

        def mouse(self, kind, x, y, button="left"):
            """kind is down, up, drag (with the button held) or move."""
            self.request("mouse", kind, x, y, button)

        def scale(self):
            """Pixels per point, times 100."""
            return self.request("scale")[0]

        def close(self):
            self.request("close")

        def fills(self, display):
            return tuple(self.request("placement")) == display.bounds and self.client_size() == display.pixels

    class Driver:
        """Loads the test driver into one launched engine process and finds its window."""

        def __init__(self):
            # Socket paths are limited to about 100 bytes, so the socket lives in a short temporary folder.
            self.folder = Path(tempfile.mkdtemp(prefix="raven-"))
            self.path = self.folder / "driver"
            self.connection = None
            self.window = None

        def environment(self, env):
            env["DYLD_INSERT_LIBRARIES"] = str(driver_library())
            env["RAVEN_TEST_DRIVER"] = str(self.path)
            return env

        def find_window(self, process):
            if self.window is None:
                if not self.path.exists():
                    return None
                self.connection = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                self.connection.settimeout(30)
                self.connection.connect(str(self.path))
                self.window = Window(self.connection)
            # "none" until the engine has created its window.
            self.window.stream.write("size\n")
            self.window.stream.flush()
            return self.window if self.window.stream.readline().startswith("ok") else None

        def close(self):
            if self.connection is not None:
                self.connection.close()
            self.path.unlink(missing_ok=True)
            self.folder.rmdir()

    class _RusageInfo(ctypes.Structure):
        _fields_ = [("uuid", ctypes.c_uint8 * 16), ("user_time", ctypes.c_uint64), ("system_time", ctypes.c_uint64),
                    ("rest", ctypes.c_uint64 * 8)]

    class _Timebase(ctypes.Structure):
        _fields_ = [("numer", ctypes.c_uint32), ("denom", ctypes.c_uint32)]

    _SYSTEM = ctypes.CDLL("/usr/lib/libSystem.B.dylib", use_errno=True)

    def process_cpu_ns(pid):
        info, timebase = _RusageInfo(), _Timebase()
        check(_SYSTEM.proc_pid_rusage(pid, 0, ctypes.byref(info)) == 0, "Could not read benchmark CPU time")
        _SYSTEM.mach_timebase_info(ctypes.byref(timebase))
        # The times are in Mach absolute time units, which are not nanoseconds on Apple silicon.
        return (info.user_time + info.system_time) * timebase.numer // timebase.denom

    class _Rect(ctypes.Structure):
        _fields_ = [("x", ctypes.c_double), ("y", ctypes.c_double), ("width", ctypes.c_double),
                    ("height", ctypes.c_double)]

    def _screen_maximum_rate(display):
        """NSScreen's maximumFramesPerSecond for a CoreGraphics display id, or 0 when no screen reports one."""
        # Loading AppKit registers NSScreen with the Objective-C runtime.
        ctypes.CDLL("/System/Library/Frameworks/AppKit.framework/AppKit")
        objc = ctypes.CDLL("/usr/lib/libobjc.A.dylib")
        objc.objc_getClass.restype = ctypes.c_void_p
        objc.objc_getClass.argtypes = (ctypes.c_char_p,)
        objc.sel_registerName.restype = ctypes.c_void_p
        objc.sel_registerName.argtypes = (ctypes.c_char_p,)
        objc.objc_autoreleasePoolPush.restype = ctypes.c_void_p
        objc.objc_autoreleasePoolPop.argtypes = (ctypes.c_void_p,)

        def send(receiver, selector, restype, argtypes=(), *arguments):
            # Each message has its own C signature, so objc_msgSend is typed again for every call.
            objc.objc_msgSend.restype = restype
            objc.objc_msgSend.argtypes = (ctypes.c_void_p, ctypes.c_void_p, *argtypes)
            return objc.objc_msgSend(receiver, objc.sel_registerName(selector), *arguments)

        pool = objc.objc_autoreleasePoolPush()
        try:
            key = send(objc.objc_getClass(b"NSString"), b"stringWithUTF8String:", ctypes.c_void_p,
                       (ctypes.c_char_p,), b"NSScreenNumber")
            screens = send(objc.objc_getClass(b"NSScreen"), b"screens", ctypes.c_void_p)
            for index in range(send(screens, b"count", ctypes.c_size_t)):
                screen = send(screens, b"objectAtIndex:", ctypes.c_void_p, (ctypes.c_size_t,), index)
                description = send(screen, b"deviceDescription", ctypes.c_void_p)
                number = send(description, b"objectForKey:", ctypes.c_void_p, (ctypes.c_void_p,), key)
                if send(number, b"unsignedIntValue", ctypes.c_uint32) != display:
                    continue
                # The property is missing before macOS 12, and an unknown selector would end the process.
                selector = objc.sel_registerName(b"maximumFramesPerSecond")
                if not send(screen, b"respondsToSelector:", ctypes.c_bool, (ctypes.c_void_p,), selector):
                    return 0
                return send(screen, b"maximumFramesPerSecond", ctypes.c_long)
            return 0
        finally:
            objc.objc_autoreleasePoolPop(pool)

    def _mode_list_maximum_rate(graphics, display, pixels):
        """The highest refresh rate among the display's modes of this pixel size, or 0 when none reports one. Modes
        of other sizes are left out, since they can run faster than the current one ever does."""
        foundation = ctypes.CDLL("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation")
        foundation.CFArrayGetCount.restype = ctypes.c_long
        foundation.CFArrayGetCount.argtypes = (ctypes.c_void_p,)
        foundation.CFArrayGetValueAtIndex.restype = ctypes.c_void_p
        foundation.CFArrayGetValueAtIndex.argtypes = (ctypes.c_void_p, ctypes.c_long)
        foundation.CFRelease.argtypes = (ctypes.c_void_p,)
        graphics.CGDisplayCopyAllDisplayModes.restype = ctypes.c_void_p
        graphics.CGDisplayCopyAllDisplayModes.argtypes = (ctypes.c_uint32, ctypes.c_void_p)
        modes = graphics.CGDisplayCopyAllDisplayModes(display, None)
        if not modes:
            return 0
        try:
            rates = [0]
            for index in range(foundation.CFArrayGetCount(modes)):
                mode = foundation.CFArrayGetValueAtIndex(modes, index)
                if (graphics.CGDisplayModeGetPixelWidth(mode),
                        graphics.CGDisplayModeGetPixelHeight(mode)) == pixels:
                    rates.append(graphics.CGDisplayModeGetRefreshRate(mode))
            return max(rates)
        finally:
            foundation.CFRelease(modes)

    def _refresh_rate(graphics, display, mode, pixels):
        """The current mode's refresh rate; for an adaptive panel, which reports 0, its maximum; 0 when unknown."""
        return (graphics.CGDisplayModeGetRefreshRate(mode) or _screen_maximum_rate(display)
                or _mode_list_maximum_rate(graphics, display, pixels))

    def displays():
        graphics = ctypes.CDLL("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics")
        graphics.CGDisplayBounds.restype = _Rect
        graphics.CGDisplayCopyDisplayMode.restype = ctypes.c_void_p
        for name in ("CGDisplayModeGetPixelWidth", "CGDisplayModeGetPixelHeight"):
            getattr(graphics, name).restype = ctypes.c_size_t
            getattr(graphics, name).argtypes = (ctypes.c_void_p,)
        graphics.CGDisplayModeGetRefreshRate.restype = ctypes.c_double
        graphics.CGDisplayModeGetRefreshRate.argtypes = (ctypes.c_void_p,)
        graphics.CGDisplayModeRelease.argtypes = (ctypes.c_void_p,)
        ids, count = (ctypes.c_uint32 * 16)(), ctypes.c_uint32()
        check(graphics.CGGetActiveDisplayList(16, ids, ctypes.byref(count)) == 0, "Could not list the displays")
        if count.value == 0:
            online = ctypes.c_uint32()
            graphics.CGGetOnlineDisplayList(16, ids, ctypes.byref(online))
            # A sleeping display is online but not active, and a window cannot fill it.
            check(online.value == 0, "Every display is asleep: wake one and run again")
        found = []
        for display in ids[:count.value]:
            bounds = graphics.CGDisplayBounds(display)
            mode = graphics.CGDisplayCopyDisplayMode(display)
            try:
                pixels = (graphics.CGDisplayModeGetPixelWidth(mode), graphics.CGDisplayModeGetPixelHeight(mode))
                hz = _refresh_rate(graphics, display, mode, pixels)
            finally:
                graphics.CGDisplayModeRelease(mode)
            # Points, from the main display's top left, as --borderless takes them on macOS.
            placement = tuple(round(value) for value in (bounds.x, bounds.y, bounds.width, bounds.height))
            found.append(Display(f"display {display}", hz, placement, pixels, display))
        return found

elif SYSTEM == "linux":
    def _library(name):
        path = ctypes.util.find_library(name)
        check(path is not None, f"Could not find the {name} library")
        return ctypes.CDLL(path)

    X11 = _library("X11")
    XTST = _library("Xtst")

    class _ClassHint(ctypes.Structure):
        _fields_ = [("res_name", ctypes.c_void_p), ("res_class", ctypes.c_void_p)]

    class _ClientData(ctypes.Union):
        _fields_ = [("b", ctypes.c_char * 20), ("s", ctypes.c_short * 10), ("l", ctypes.c_long * 5)]

    class _ClientMessageEvent(ctypes.Structure):
        _fields_ = [("type", ctypes.c_int), ("serial", ctypes.c_ulong), ("send_event", ctypes.c_int),
                    ("display", ctypes.c_void_p), ("window", ctypes.c_ulong), ("message_type", ctypes.c_ulong),
                    ("format", ctypes.c_int), ("data", _ClientData)]

    class _XEvent(ctypes.Union):
        _fields_ = [("type", ctypes.c_int), ("xclient", _ClientMessageEvent), ("pad", ctypes.c_long * 24)]

    X11.XOpenDisplay.argtypes = (ctypes.c_char_p,)
    X11.XOpenDisplay.restype = ctypes.c_void_p
    X11.XCloseDisplay.argtypes = (ctypes.c_void_p,)
    X11.XDefaultRootWindow.argtypes = (ctypes.c_void_p,)
    X11.XDefaultRootWindow.restype = ctypes.c_ulong
    X11.XDefaultScreen.argtypes = (ctypes.c_void_p,)
    X11.XDefaultScreen.restype = ctypes.c_int
    X11.XInternAtom.argtypes = (ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int)
    X11.XInternAtom.restype = ctypes.c_ulong
    X11.XFree.argtypes = (ctypes.c_void_p,)
    X11.XFlush.argtypes = (ctypes.c_void_p,)
    X11.XSync.argtypes = (ctypes.c_void_p, ctypes.c_int)
    X11.XQueryTree.argtypes = (ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong),
                               ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.POINTER(ctypes.c_ulong)),
                               ctypes.POINTER(ctypes.c_uint))
    X11.XGetClassHint.argtypes = (ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(_ClassHint))
    X11.XGetWindowProperty.argtypes = (ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_long,
                                       ctypes.c_long, ctypes.c_int, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong),
                                       ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_ulong),
                                       ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.POINTER(ctypes.c_ubyte)))
    X11.XGetGeometry.argtypes = (ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong),
                                 ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
                                 ctypes.POINTER(ctypes.c_uint), ctypes.POINTER(ctypes.c_uint),
                                 ctypes.POINTER(ctypes.c_uint), ctypes.POINTER(ctypes.c_uint))
    X11.XTranslateCoordinates.argtypes = (ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_int,
                                          ctypes.c_int, ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
                                          ctypes.POINTER(ctypes.c_ulong))
    X11.XResizeWindow.argtypes = (ctypes.c_void_p, ctypes.c_ulong, ctypes.c_uint, ctypes.c_uint)
    X11.XRaiseWindow.argtypes = (ctypes.c_void_p, ctypes.c_ulong)
    X11.XSetInputFocus.argtypes = (ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_ulong)
    X11.XKeysymToKeycode.argtypes = (ctypes.c_void_p, ctypes.c_ulong)
    X11.XKeysymToKeycode.restype = ctypes.c_ubyte
    X11.XSendEvent.argtypes = (ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_long,
                               ctypes.POINTER(_XEvent))
    XTST.XTestQueryExtension.argtypes = (ctypes.c_void_p, ctypes.POINTER(ctypes.c_int),
                                         ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
                                         ctypes.POINTER(ctypes.c_int))
    XTST.XTestFakeKeyEvent.argtypes = (ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong)
    XTST.XTestFakeButtonEvent.argtypes = (ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong)
    XTST.XTestFakeMotionEvent.argtypes = (ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                                          ctypes.c_ulong)

    KEY_SYMS = {"F4": 0xFFC1, "F7": 0xFFC4, "F8": 0xFFC5, "Space": 0x20, "Escape": 0xFF1B,
                **{letter: ord(letter.lower()) for letter in "DFHJKLRSWZ"}}
    MODIFIER_SYMS = {"c": 0xFFEB, "s": 0xFFE1, "t": 0xFFE3, "a": 0xFFE9}
    BUTTONS = {"left": 1, "right": 3}

    class Window:
        """The engine window, driven with XTest events."""

        def __init__(self, display, handle, pid):
            self.display = display
            self.handle = handle
            self.pid = pid
            self.held = ""

        def _focus(self):
            X11.XRaiseWindow(self.display, self.handle)
            X11.XSetInputFocus(self.display, self.handle, 2, 0)
            X11.XFlush(self.display)

        def _key(self, symbol, down):
            keycode = X11.XKeysymToKeycode(self.display, symbol)
            check(keycode != 0, f"Could not map X11 key symbol {symbol:#x}")
            check(XTST.XTestFakeKeyEvent(self.display, keycode, int(down), 0),
                  f"Could not send X11 key event {symbol:#x}")
            X11.XFlush(self.display)

        def key(self, name, down):
            self._focus()
            self._key(KEY_SYMS[name], down)

        def client_size(self):
            root, x, y = ctypes.c_ulong(), ctypes.c_int(), ctypes.c_int()
            width, height, border, depth = (ctypes.c_uint() for _ in range(4))
            check(X11.XGetGeometry(self.display, self.handle, ctypes.byref(root), ctypes.byref(x), ctypes.byref(y),
                                   ctypes.byref(width), ctypes.byref(height), ctypes.byref(border),
                                   ctypes.byref(depth)), "Could not read X11 window dimensions")
            return width.value, height.value

        def resize(self, width, height):
            X11.XResizeWindow(self.display, self.handle, width, height)
            X11.XSync(self.display, 0)
            if self.client_size() != (width, height):
                self._resize_hyprland(width, height)

        def _hyprland_client(self):
            if not os.environ.get("HYPRLAND_INSTANCE_SIGNATURE"):
                return None
            check(shutil.which("hyprctl") is not None, "hyprctl is required to resize windows under Hyprland")
            clients = json.loads(subprocess.run(["hyprctl", "clients", "-j"], capture_output=True,
                                                text=True, check=True).stdout)
            matches = [client for client in clients if client.get("pid") == self.pid]
            check(len(matches) == 1, f"Could not identify the Hyprland window for process {self.pid}")
            return matches[0]

        @staticmethod
        def _hyprland_dispatch(code):
            result = subprocess.run(["hyprctl", "dispatch", code], capture_output=True, text=True, check=True)
            check(result.stdout.strip() == "ok", f"Hyprland refused window operation: {result.stdout.strip()}")

        def _resize_hyprland(self, width, height):
            client = self._hyprland_client()
            if client is None:
                return
            address = client["address"]
            selector = f"address:{address}"
            self._hyprland_dispatch(
                f'hl.dsp.window.float({{ action = "enable", window = "{selector}" }})')
            client = self._hyprland_client()
            logical_width, logical_height = client["size"]
            physical_width, physical_height = self.client_size()
            check(logical_width > 0 and logical_height > 0,
                  "Hyprland reported an empty window size")
            logical_width = round(width * logical_width / physical_width)
            logical_height = round(height * logical_height / physical_height)
            self._hyprland_dispatch(
                f'hl.dsp.window.resize({{ x = {logical_width}, y = {logical_height}, relative = false, '
                f'window = "{selector}" }})')
            X11.XSync(self.display, 0)
            check(self.client_size() == (width, height),
                  f"Hyprland could not resize the benchmark window to {width} x {height}")

        def click(self, x, y, down):
            self.mouse("down" if down else "up", x, y)

        def mods(self, letters):
            desired = set(letters) - {"-"}
            check(desired <= set(MODIFIER_SYMS), f"Unsupported Linux modifier among {letters!r}")
            self._focus()
            for letter, symbol in MODIFIER_SYMS.items():
                if (letter in desired) != (letter in self.held):
                    self._key(symbol, letter in desired)
            self.held = "".join(letter for letter in MODIFIER_SYMS if letter in desired)

        def mouse(self, kind, x, y, button="left"):
            check(kind in ("down", "up", "drag", "move"), f"Unsupported mouse action {kind!r}")
            check(button in BUTTONS, f"Unsupported mouse button {button!r}")
            root_x, root_y, child = ctypes.c_int(), ctypes.c_int(), ctypes.c_ulong()
            root = X11.XDefaultRootWindow(self.display)
            check(X11.XTranslateCoordinates(self.display, self.handle, root, x, y, ctypes.byref(root_x),
                                            ctypes.byref(root_y), ctypes.byref(child)),
                  "Could not translate X11 client coordinates")
            self._focus()
            check(XTST.XTestFakeMotionEvent(self.display, X11.XDefaultScreen(self.display), root_x.value,
                                            root_y.value, 0), "Could not move the X11 pointer")
            if kind in ("down", "up"):
                check(XTST.XTestFakeButtonEvent(self.display, BUTTONS[button], int(kind == "down"), 0),
                      f"Could not send X11 {button} button event")
            X11.XFlush(self.display)

        def scale(self):
            return 100

        def close(self):
            protocols = X11.XInternAtom(self.display, b"WM_PROTOCOLS", 0)
            delete = X11.XInternAtom(self.display, b"WM_DELETE_WINDOW", 0)
            event = _XEvent()
            event.xclient.type = 33
            event.xclient.send_event = 1
            event.xclient.display = self.display
            event.xclient.window = self.handle
            event.xclient.message_type = protocols
            event.xclient.format = 32
            event.xclient.data.l[0] = delete
            check(X11.XSendEvent(self.display, self.handle, 0, 0, ctypes.byref(event)),
                  "Could not close the X11 window")
            X11.XFlush(self.display)

        def place(self, display):
            client = self._hyprland_client()
            if client is None:
                return
            monitors = json.loads(subprocess.run(["hyprctl", "monitors", "-j"], capture_output=True,
                                                 text=True, check=True).stdout)
            matches = [monitor for monitor in monitors if monitor.get("name") == display.handle]
            check(len(matches) == 1, f"Could not identify Linux display {display.name!r} in Hyprland")
            monitor = matches[0]
            address = client["address"]
            selector = f"address:{address}"
            self._hyprland_dispatch(
                f'hl.dsp.window.move({{ monitor = "{monitor["name"]}", window = "{selector}" }})')
            self._hyprland_dispatch(
                f'hl.dsp.window.float({{ action = "enable", window = "{selector}" }})')
            self.resize(*display.pixels)
            self._hyprland_dispatch(
                f'hl.dsp.window.move({{ x = {monitor["x"]}, y = {monitor["y"]}, relative = false, '
                f'window = "{selector}" }})')
            X11.XSync(self.display, 0)

        def fills(self, display):
            root, x, y = ctypes.c_ulong(), ctypes.c_int(), ctypes.c_int()
            width, height, border, depth = (ctypes.c_uint() for _ in range(4))
            if not X11.XGetGeometry(self.display, self.handle, ctypes.byref(root), ctypes.byref(x), ctypes.byref(y),
                                    ctypes.byref(width), ctypes.byref(height), ctypes.byref(border),
                                    ctypes.byref(depth)):
                return False
            root_x, root_y, child = ctypes.c_int(), ctypes.c_int(), ctypes.c_ulong()
            if not X11.XTranslateCoordinates(self.display, self.handle, X11.XDefaultRootWindow(self.display), 0, 0,
                                             ctypes.byref(root_x), ctypes.byref(root_y), ctypes.byref(child)):
                return False
            return (root_x.value, root_y.value, width.value, height.value) == display.bounds

    class Driver:
        """Finds and drives one launched engine window through X11."""

        def __init__(self):
            self.display = X11.XOpenDisplay(None)
            check(self.display, "Could not connect to the X11 display")
            event_base, error_base, major, minor = (ctypes.c_int() for _ in range(4))
            if not XTST.XTestQueryExtension(self.display, ctypes.byref(event_base), ctypes.byref(error_base),
                                            ctypes.byref(major), ctypes.byref(minor)):
                X11.XCloseDisplay(self.display)
                self.display = None
                check(False, "The X11 server does not provide the XTest extension")

        def environment(self, env):
            return env

        def _class_name(self, window):
            hint = _ClassHint()
            if not X11.XGetClassHint(self.display, window, ctypes.byref(hint)):
                return None
            try:
                return ctypes.string_at(hint.res_class).decode(errors="replace") if hint.res_class else None
            finally:
                if hint.res_name:
                    X11.XFree(hint.res_name)
                if hint.res_class:
                    X11.XFree(hint.res_class)

        def _pid(self, window):
            atom = X11.XInternAtom(self.display, b"_NET_WM_PID", 1)
            if not atom:
                return None
            actual_type, actual_format = ctypes.c_ulong(), ctypes.c_int()
            count, remaining = ctypes.c_ulong(), ctypes.c_ulong()
            data = ctypes.POINTER(ctypes.c_ubyte)()
            result = X11.XGetWindowProperty(self.display, window, atom, 0, 1, 0, 0,
                                            ctypes.byref(actual_type), ctypes.byref(actual_format),
                                            ctypes.byref(count), ctypes.byref(remaining), ctypes.byref(data))
            try:
                if result == 0 and data and actual_format.value == 32 and count.value == 1:
                    return ctypes.cast(data, ctypes.POINTER(ctypes.c_ulong))[0]
                return None
            finally:
                if data:
                    X11.XFree(data)

        def find_window(self, process):
            root = X11.XDefaultRootWindow(self.display)
            pending = [root]
            matches = []
            while pending:
                parent = pending.pop()
                root_return, parent_return = ctypes.c_ulong(), ctypes.c_ulong()
                children = ctypes.POINTER(ctypes.c_ulong)()
                count = ctypes.c_uint()
                if not X11.XQueryTree(self.display, parent, ctypes.byref(root_return), ctypes.byref(parent_return),
                                      ctypes.byref(children), ctypes.byref(count)):
                    continue
                try:
                    for child in children[:count.value] if children else ():
                        if self._class_name(child) == "RavenEngine":
                            matches.append((child, self._pid(child)))
                        else:
                            pending.append(child)
                finally:
                    if children:
                        X11.XFree(children)
            owned = [window for window, pid in matches if pid == process.pid]
            if len(owned) == 1:
                return Window(self.display, owned[0], process.pid)
            if not owned and len(matches) == 1 and matches[0][1] is None:
                return Window(self.display, matches[0][0], process.pid)
            return None

        def close(self):
            if self.display:
                X11.XCloseDisplay(self.display)
                self.display = None

    def process_cpu_ns(pid):
        stat = Path(f"/proc/{pid}/stat").read_text(encoding="ascii")
        fields = stat[stat.rfind(")") + 1:].split()
        ticks = int(fields[11]) + int(fields[12])
        return ticks * 1_000_000_000 // os.sysconf("SC_CLK_TCK")

    def displays():
        check(shutil.which("xrandr") is not None, "xrandr is required to list Linux displays")
        result = subprocess.run(["xrandr", "--current"], capture_output=True, text=True, check=True)
        found = []
        for index, line in enumerate(result.stdout.splitlines()):
            match = re.match(r"^(\S+) connected(?: primary)? (\d+)x(\d+)\+(-?\d+)\+(-?\d+)", line)
            if not match:
                continue
            name, width, height, x, y = match.groups()
            hz = 0.0
            for mode in result.stdout.splitlines()[index + 1:]:
                if not mode.startswith((" ", "\t")):
                    break
                current = re.match(r"^\s+\d+x\d+\s+([\d.]+)\*", mode)
                if current:
                    hz = float(current.group(1))
                    break
            pixels = (int(width), int(height))
            bounds = (int(x), int(y), *pixels)
            found.append(Display(name, hz, bounds, pixels, name))
        return found

    def place_window(window, display):
        window.place(display)


def fastest_display():
    """The display with the highest refresh rate, for native-resolution measurements."""
    require_driver()
    found = displays()
    check(found, "Could not find a display for the benchmark")
    fastest = max(found, key=lambda display: display.hz)
    if not fastest.hz:
        print(f"The refresh rate is unknown for {fastest.name}, chosen as the fastest display")
    return fastest


def main_display():
    """The display whose bounds start at (0, 0), where a window with no placement options opens: the primary
    monitor on Windows."""
    require_driver()
    found = [display for display in displays() if display.bounds[:2] == (0, 0)]
    check(found, "Could not find the main display")
    return found[0]


def placement_options(display):
    """Launch options that make the engine window fill display at its native resolution."""
    return ["--borderless", *(str(value) for value in display.bounds)]


if SYSTEM != "linux":
    def place_window(window, display):
        pass


def wait_for_window(driver, process, timeout, log):
    require_driver()
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline and process.poll() is None:
        window = driver.find_window(process)
        if window:
            return window
        time.sleep(.015)
    raise RuntimeError(f"Timed out waiting for window. See {log}")


def launch_environment(driver, env=None):
    """The environment for one engine launch: the caller's, plus what the driver needs."""
    return driver.environment(dict(os.environ if env is None else env))
