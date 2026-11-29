"""Display-free helpers for tools/desktop.py.

- LiveFrameReader: the newest whole frame from `hvm run --frame-shm PATH` (HVF2, written by
  tests/runner/LiveFrame.hpp), read straight from the mapped file at the display's rate.
- Rotation and touch mapping for UIKit's interface orientation: the same table as the iPhone
  app (app/HydrogenVM/PlayerGeometry.swift guestPoint) and the Android app
  (android/app/src/main/cpp/hvm_android.cpp toFramebuffer).
- The `hvm import` output, for APKs (they have no Payload/ folder to read up front).
- The shareable report zip (Ctrl+R in the viewer).

No pygame here, so the tests run on any machine.
"""
from __future__ import annotations

from dataclasses import dataclass
import mmap
import os
from pathlib import Path
import struct
import zipfile

HVF2_MAGIC = b'HVF2'
HEADER_BYTES = 64
MAX_SIDE = 8192
PORTRAIT, UPSIDE_DOWN, LANDSCAPE_RIGHT, LANDSCAPE_LEFT = 1, 2, 3, 4


@dataclass(frozen=True)
class Frame:
    width: int          # pixels of the portrait framebuffer
    height: int
    scale: float        # pixels per screen point
    orientation: int    # UIInterfaceOrientation: 1 portrait, 2 upside down, 3 landscape right, 4 landscape left
    sequence: int
    pixels: bytes       # RGBA, premultiplied, row-major, always portrait

    @property
    def points(self):
        """The portrait screen size in points, the space touches are sent in."""
        return self.width / self.scale, self.height / self.scale


class LiveFrameReader:
    """Seqlock reader for the HVF2 file. poll() returns a Frame only when a newer whole frame
    is there: the sequence is even and unchanged across the copy. The file only grows; the
    reader maps it again when a frame needs more bytes than its mapping holds."""

    def __init__(self, path):
        self.path = Path(path)
        self._file = None
        self._map = None
        self._last = 0

    def _open(self):
        if self._map is not None:
            return True
        try:
            handle = open(self.path, 'rb')
        except FileNotFoundError:
            return False
        size = os.fstat(handle.fileno()).st_size
        if size < HEADER_BYTES:
            handle.close()
            return False
        self._file = handle
        self._map = mmap.mmap(handle.fileno(), size, access=mmap.ACCESS_READ)
        return True

    def close(self):
        if self._map is not None:
            self._map.close()
        if self._file is not None:
            self._file.close()
        self._map = self._file = None

    def reset(self):
        """Forget the last frame and the mapping (the engine was started again)."""
        self.close()
        self._last = 0

    def poll(self, attempts=4):
        if not self._open():
            return None
        for _ in range(attempts):
            view = self._map
            if view[:4] != HVF2_MAGIC:
                return None
            sequence = struct.unpack_from('<I', view, 4)[0]
            if sequence & 1:
                continue                        # the engine is writing a frame
            if sequence == 0 or sequence == self._last:
                return None                     # no frame yet, or nothing new
            width, height, scale, _, orientation = struct.unpack_from('<IIfII', view, 8)
            if not (0 < width <= MAX_SIDE and 0 < height <= MAX_SIDE):
                return None
            size = width * height * 4
            if HEADER_BYTES + size > len(view):
                self.close()                    # the file grew: map all of it
                if not self._open() or HEADER_BYTES + size > len(self._map):
                    return None
                continue
            pixels = view[HEADER_BYTES:HEADER_BYTES + size]
            if struct.unpack_from('<I', view, 4)[0] != sequence:
                continue                        # torn: a newer frame started during the copy
            self._last = sequence
            return Frame(width, height, scale if 0 < scale <= 8 else 2.0,
                         orientation if PORTRAIT <= orientation <= LANDSCAPE_LEFT else PORTRAIT,
                         sequence, pixels)
        return None


def is_landscape(orientation):
    return orientation in (LANDSCAPE_RIGHT, LANDSCAPE_LEFT)


def rotation_degrees(orientation):
    """Counter-clockwise turn (pygame.transform.rotate's sense) that shows the portrait
    framebuffer upright for this interface orientation."""
    return {UPSIDE_DOWN: 180, LANDSCAPE_RIGHT: 90, LANDSCAPE_LEFT: -90}.get(orientation, 0)


def upright_size(width, height, orientation):
    return (height, width) if is_landscape(orientation) else (width, height)


def to_framebuffer(orientation, u, v):
    """(u, v) in 0..1 across the upright picture to (x, y) in 0..1 across the portrait framebuffer."""
    if orientation == UPSIDE_DOWN:
        return 1 - u, 1 - v
    if orientation == LANDSCAPE_LEFT:
        return v, 1 - u
    if orientation == LANDSCAPE_RIGHT:
        return 1 - v, u
    return u, v


def touch_point(u, v, orientation, points):
    """A position in the upright picture to the guest's portrait screen point, as the phone apps do."""
    u = min(max(u, 0.0), 1.0)
    v = min(max(v, 0.0), 1.0)
    x, y = to_framebuffer(orientation, u, v)
    width, height = points
    return min(x * width, max(0.0, width - 0.5)), min(y * height, max(0.0, height - 0.5))


IMPORT_KEYS = ('bundle', 'executable', 'id', 'name', 'display', 'version', 'minOS', 'runnable', 'problem')


def parse_import_output(text):
    """`hvm import` prints `key: value` lines (tests/runner/HvmCli.cpp printInfo)."""
    info = {}
    for line in text.splitlines():
        key, separator, value = line.partition(': ')
        if separator and key in IMPORT_KEYS and key not in info:
            info[key] = value.strip()
    return info


def safe_container_name(bundle_id):
    if not isinstance(bundle_id, str) or not bundle_id or bundle_id in ('.', '..'):
        raise ValueError('Invalid bundle identifier')
    for ch in '/\\:':
        bundle_id = bundle_id.replace(ch, '_')
    return bundle_id


REPORT_SKIP_SUFFIXES = ('.wav',)   # captured audio can be hundreds of MB; audio.json describes it


def write_report_zip(session, destination=None):
    """Zip a viewer session folder (logs, report, screenshots) to share with a bug report."""
    session = Path(session)
    destination = Path(destination) if destination else session.with_name(session.name + '-report.zip')
    with zipfile.ZipFile(destination, 'w', zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(session.rglob('*')):
            if path.is_file() and path.suffix.lower() not in REPORT_SKIP_SUFFIXES:
                archive.write(path, Path(session.name) / path.relative_to(session))
    return destination
