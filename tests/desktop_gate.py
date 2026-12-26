"""Preflight for tests that need a visible macOS desktop session.

When the macOS login session is locked (``CGSSessionScreenIsLocked``), the
window server hides application windows and ScreenCaptureKit reports no
displays, so window/capture tests cannot observe real UI. Those tests call
``skip_if_locked`` / ``require_desktop`` so a locked run reports an explicit
environment skip instead of a misleading failure; an unlocked run still
exercises them.
"""
import plistlib
import subprocess
import sys
import unittest

REASON = "macOS session is locked (CGSSessionScreenIsLocked); needs a visible desktop"


def screen_locked():
    if sys.platform != "darwin":
        return False
    try:
        out = subprocess.run(["ioreg", "-n", "Root", "-d1", "-a"],
                             capture_output=True, timeout=5).stdout
        data = plistlib.loads(out)
    except Exception:
        return False
    return bool(data.get("CGSSessionScreenIsLocked"))


def require_desktop():
    if screen_locked():
        raise unittest.SkipTest(REASON)


def skip_if_locked(testcase=None):
    if not screen_locked():
        return False
    if testcase is not None and hasattr(testcase, "skipTest"):
        testcase.skipTest(REASON)
    raise unittest.SkipTest(REASON)
