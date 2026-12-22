"""tools/desktop_frames.py: the viewer's frame reader, rotation, touch mapping and report zip.

The HVF2 bytes here follow tests/runner/LiveFrame.hpp; fulltest checks the C++ writer against
the same layout ("--frame-shm HVF2 file").
"""
import struct
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import desktop_frames as df  # noqa: E402


def write_hvf2(path, sequence, width, height, scale, orientation, pixels, capacity=None):
    capacity = capacity if capacity is not None else len(pixels)
    header = struct.pack('<4sIIIfII', b'HVF2', sequence, width, height, scale, capacity, orientation)
    data = header.ljust(64, b'\0') + pixels
    data = data.ljust(64 + capacity, b'\0')
    with open(path, 'r+b' if Path(path).exists() else 'wb') as handle:
        handle.seek(0)
        handle.write(data)


class LiveFrameReaderTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.path = Path(self.dir.name) / 'frame.hvf2'

    def tearDown(self):
        self.dir.cleanup()

    def test_missing_or_empty_file_has_no_frame(self):
        reader = df.LiveFrameReader(self.path)
        self.assertIsNone(reader.poll())
        self.path.write_bytes(b'')
        self.assertIsNone(reader.poll())
        reader.close()

    def test_whole_frame_is_read_once(self):
        pixels = bytes(range(2 * 3 * 4))
        write_hvf2(self.path, 2, 2, 3, 2.0, 3, pixels, capacity=64)
        reader = df.LiveFrameReader(self.path)
        frame = reader.poll()
        self.assertIsNotNone(frame)
        self.assertEqual((frame.width, frame.height, frame.scale, frame.orientation, frame.sequence),
                         (2, 3, 2.0, 3, 2))
        self.assertEqual(frame.pixels, pixels)
        self.assertEqual(frame.points, (1.0, 1.5))
        self.assertIsNone(reader.poll(), 'the same sequence is not a new frame')
        reader.close()

    def test_frame_being_written_is_skipped(self):
        write_hvf2(self.path, 2, 1, 1, 1.0, 1, b'\1\2\3\4')
        reader = df.LiveFrameReader(self.path)
        self.assertIsNotNone(reader.poll())
        write_hvf2(self.path, 3, 1, 1, 1.0, 1, b'\5\6\7\10')   # odd: the engine is mid-write
        self.assertIsNone(reader.poll())
        write_hvf2(self.path, 4, 1, 1, 1.0, 1, b'\5\6\7\10')
        self.assertEqual(reader.poll().pixels, b'\5\6\7\10')
        reader.close()

    def test_no_frame_before_the_first_publish(self):
        write_hvf2(self.path, 0, 0, 0, 0.0, 0, b'', capacity=16)
        reader = df.LiveFrameReader(self.path)
        self.assertIsNone(reader.poll())
        reader.close()

    def test_grown_file_is_mapped_again(self):
        write_hvf2(self.path, 2, 1, 1, 2.0, 1, b'\1\1\1\1', capacity=4)
        reader = df.LiveFrameReader(self.path)
        self.assertIsNotNone(reader.poll())
        big = bytes([9]) * (4 * 4 * 4)
        write_hvf2(self.path, 4, 4, 4, 2.0, 4, big)
        frame = reader.poll()
        self.assertIsNotNone(frame)
        self.assertEqual((frame.width, frame.height, frame.orientation), (4, 4, 4))
        self.assertEqual(frame.pixels, big)
        reader.close()

    def test_bad_magic_and_sizes_are_ignored(self):
        self.path.write_bytes(b'HVF1'.ljust(80, b'\0'))
        reader = df.LiveFrameReader(self.path)
        self.assertIsNone(reader.poll())
        reader.close()
        write_hvf2(self.path, 2, 9000, 1, 1.0, 1, b'', capacity=16)
        reader = df.LiveFrameReader(self.path)
        self.assertIsNone(reader.poll())
        reader.close()

    def test_out_of_range_scale_and_orientation_fall_back(self):
        write_hvf2(self.path, 2, 1, 1, 0.0, 9, b'\0\0\0\0')
        reader = df.LiveFrameReader(self.path)
        frame = reader.poll()
        self.assertEqual((frame.scale, frame.orientation), (2.0, df.PORTRAIT))
        reader.close()


class OrientationTests(unittest.TestCase):
    # The phone apps' table (PlayerGeometry.guestPoint, hvm_android.cpp toFramebuffer): the
    # upright picture's top-left corner is this corner of the portrait framebuffer.
    def test_corners_follow_the_phone_apps(self):
        self.assertEqual(df.to_framebuffer(df.PORTRAIT, 0, 0), (0, 0))
        self.assertEqual(df.to_framebuffer(df.UPSIDE_DOWN, 0, 0), (1, 1))
        self.assertEqual(df.to_framebuffer(df.LANDSCAPE_RIGHT, 0, 0), (1, 0))
        self.assertEqual(df.to_framebuffer(df.LANDSCAPE_LEFT, 0, 0), (0, 1))
        self.assertEqual(df.to_framebuffer(df.LANDSCAPE_RIGHT, 0, 1), (0, 0))
        self.assertEqual(df.to_framebuffer(df.LANDSCAPE_LEFT, 1, 0), (0, 0))

    def test_rotation_matches_the_touch_table(self):
        # pygame.transform.rotate turns counter-clockwise: +90 takes the framebuffer's top edge
        # to the left, which is where landscape right's table puts it (u = 0 is y = 0).
        self.assertEqual(df.rotation_degrees(df.PORTRAIT), 0)
        self.assertEqual(df.rotation_degrees(df.UPSIDE_DOWN), 180)
        self.assertEqual(df.rotation_degrees(df.LANDSCAPE_RIGHT), 90)
        self.assertEqual(df.rotation_degrees(df.LANDSCAPE_LEFT), -90)
        self.assertEqual(df.upright_size(640, 1136, df.LANDSCAPE_LEFT), (1136, 640))
        self.assertEqual(df.upright_size(640, 1136, df.UPSIDE_DOWN), (640, 1136))

    def test_touch_points_are_portrait_points_clamped_inside(self):
        points = (320.0, 568.0)
        self.assertEqual(df.touch_point(0.5, 0.5, df.PORTRAIT, points), (160.0, 284.0))
        self.assertEqual(df.touch_point(0.25, 0.0, df.LANDSCAPE_RIGHT, points), (319.5, 142.0))
        self.assertEqual(df.touch_point(-1, 2, df.PORTRAIT, points), (0.0, 567.5))


class ImportAndReportTests(unittest.TestCase):
    def test_import_output_is_parsed(self):
        out = ('bundle: /x/net.example/Game.app\nexecutable: /x/net.example/Game.app/lib/a.so\n'
               'id: net.example\nname: Game\ndisplay: The Game\nrunnable: 1\nicon: /x/i.png\n')
        info = df.parse_import_output(out)
        self.assertEqual(info['bundle'], '/x/net.example/Game.app')
        self.assertEqual(info['id'], 'net.example')
        self.assertEqual(info['display'], 'The Game')
        self.assertEqual(info['runnable'], '1')
        self.assertNotIn('icon', info)

    def test_container_names_are_safe(self):
        self.assertEqual(df.safe_container_name('a/b\\c:d'), 'a_b_c_d')
        for bad in ('', '.', '..', None):
            with self.assertRaises(ValueError):
                df.safe_container_name(bad)

    def test_report_zip_holds_the_session_without_audio(self):
        with tempfile.TemporaryDirectory() as root:
            session = Path(root) / '20261129-120000-abcdef'
            (session / 'nested').mkdir(parents=True)
            (session / 'runtime.log').write_text('log')
            (session / 'nested' / 'shot.png').write_bytes(b'png')
            (session / 'audio.wav').write_bytes(b'\0' * 100)
            target = df.write_report_zip(session)
            self.assertEqual(target.name, '20261129-120000-abcdef-report.zip')
            with zipfile.ZipFile(target) as archive:
                names = sorted(archive.namelist())
            self.assertEqual(names, ['20261129-120000-abcdef/nested/shot.png', '20261129-120000-abcdef/runtime.log'])


if __name__ == '__main__':
    unittest.main()
