#!/usr/bin/env python3
"""Local desktop viewer for hvm (iOS .ipa and Android .apk); no server, guest network, or asset patches."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import tempfile
import time
import uuid
import zipfile

os.environ.setdefault('PYGAME_HIDE_SUPPORT_PROMPT', '1')
import pygame
from desktop_audio import DesktopAudio
from desktop_frames import (LiveFrameReader, is_landscape, parse_import_output, rotation_degrees,
                            safe_container_name, touch_point, upright_size, write_report_zip)

PINNED_CLASH_SHA256 = '29269ede437f39ffa62fb4234a1c323303ef417e7eb6ddc5c86f9be76e08fb3f'


def prepare_bundle(hvm, ipa, root, digest, log):
    """Never re-import over a sandbox: importIpa replaces its whole container."""
    with zipfile.ZipFile(ipa) as archive:
        infos = [name for name in archive.namelist() if name.startswith('Payload/') and
                 len(name.split('/')) == 3 and name.endswith('.app/Info.plist')]
        if len(infos) != 1:
            raise ValueError('Expected one top-level app bundle')
        info = plistlib.loads(archive.read(infos[0]))
        bundle_id = safe_container_name(info['CFBundleIdentifier'])
        app_name = infos[0].split('/')[1]
        executable = info['CFBundleExecutable']
        if Path(executable).name != executable or executable in ('.', '..'):
            raise ValueError('Unsafe executable name')
        container = root / bundle_id
        bundle = container / app_name
        stamp = container / '.hvm-client-sha256'
        if bundle.is_dir():
            if stamp.exists():
                if stamp.read_text().strip() != digest:
                    raise ValueError('This sandbox belongs to another IPA. Use a different --home; existing saves were preserved.')
            else:
                # Adopt an existing installation only after checking its metadata
                # and executable, preserving all of its Documents/Library files.
                for name in ('Info.plist', executable):
                    if (bundle / name).read_bytes() != archive.read(f'Payload/{app_name}/{name}'):
                        raise ValueError('Existing bundle differs from the IPA. Use a different --home; existing files were preserved.')
        else:
            if container.exists():
                raise ValueError('Sandbox exists without its app bundle. Use a different --home; existing files were preserved.')
            subprocess.run([str(hvm), 'import', str(ipa), str(root)], stdout=log, stderr=subprocess.STDOUT, check=True)
        stamp.write_text(digest + '\n')
        return bundle, container, info.get('CFBundleDisplayName') or info.get('CFBundleName') or app_name[:-4]


def prepare_android(hvm, apk, root, digest, log):
    """An APK has no Payload/ folder to read before importing, so a sandbox is found by the
    APK's checksum, and a new one is imported into a staging folder first: importing never
    replaces an existing container (its saves stay)."""
    for stamp in sorted(root.glob('*/.hvm-client-sha256')):
        if stamp.read_text().strip() == digest:
            container = stamp.parent
            bundles = [p for p in container.iterdir() if p.suffix == '.app' and (p / 'Info.plist').exists()]
            if len(bundles) == 1:
                with (bundles[0] / 'Info.plist').open('rb') as handle:
                    info = plistlib.load(handle)
                return bundles[0], container, info.get('CFBundleDisplayName') or info.get('CFBundleName') or bundles[0].stem
    staging = root / f'.import-{uuid.uuid4().hex[:8]}'
    staging.mkdir()
    try:
        result = subprocess.run([str(hvm), 'import', str(apk), str(staging)], capture_output=True, text=True)
        log.write(result.stdout + result.stderr)
        log.flush()
        info = parse_import_output(result.stdout)
        if result.returncode != 0 or info.get('runnable') != '1' or not info.get('bundle'):
            raise ValueError('This APK cannot run: ' + (info.get('problem') or result.stderr.strip() or 'import failed'))
        staged_bundle = Path(info['bundle'])
        container = root / safe_container_name(info.get('id') or staged_bundle.parent.name)
        if container.exists():
            raise ValueError('A sandbox for this app belongs to another APK. Use a different --home; existing saves were preserved.')
        shutil.move(str(staged_bundle.parent), str(container))
        (container / '.hvm-client-sha256').write_text(digest + '\n')
        return container / staged_bundle.name, container, info.get('display') or info.get('name') or staged_bundle.stem
    finally:
        shutil.rmtree(staging, ignore_errors=True)


ANDROID_SUFFIXES = ('.apk', '.xapk', '.apks', '.apkm')


def viewport(window_size, image_size):
    width, height = window_size
    iw, ih = image_size
    factor = min(width / iw, height / ih)
    rect = pygame.Rect(0, 0, max(1, round(iw * factor)), max(1, round(ih * factor)))
    rect.center = (width // 2, height // 2)
    return rect


def point(position, rect, frame):
    """A window position over the shown picture to the guest's portrait screen point."""
    u = (position[0] - rect.x) / max(1, rect.width)
    v = (position[1] - rect.y) / max(1, rect.height)
    return touch_point(u, v, frame.orientation, frame.points)


def upright_surface(frame):
    """The guest picture as an opaque surface, turned upright for the interface orientation.
    The guest RGB is already premultiplied: show it over black without using alpha again."""
    surface = pygame.image.frombuffer(frame.pixels, (frame.width, frame.height), 'RGBX')
    angle = rotation_degrees(frame.orientation)
    return pygame.transform.rotate(surface, angle) if angle else surface.copy()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--hvm', required=True, type=Path)
    parser.add_argument('--app', '--ipa', dest='app', required=True, type=Path, help='An .ipa or an Android .apk (.xapk/.apks/.apkm)')
    parser.add_argument('--home', required=True, type=Path)
    parser.add_argument('--out', required=True, type=Path)
    parser.add_argument('--pinned-clash', action='store_true')
    parser.add_argument('--versioned-home', action='store_true', help='Keep each app checksum in its own persistent sandbox')
    parser.add_argument('--seconds', type=float, default=0, help='Automatically stop after this many seconds')
    parser.add_argument('--exit-on-stop', action='store_true')
    parser.add_argument('--tap', help='Schedule one touch through the live input bridge: X,Y@seconds')
    parser.add_argument('--mute', action='store_true', help='Disable the guest mixer output')
    parser.add_argument('--capture-audio', action='store_true', help='Save delivered audio as session/audio.wav')
    parser.add_argument('--loopback-network',action='store_true',help='Allow guest TCP only to loopback for a local peer')
    parser.add_argument('--gpu', action='store_true', help='Require the shared host GLES backend (the default tries it and falls back to software)')
    parser.add_argument('--software', action='store_true', help='Draw with the software renderer only')
    parser.add_argument('--no-phone', action='store_true', help='Run as a Linux host rather than like the iPhone (4 KB pages, no memory limit)')
    parser.add_argument('--offline-clash',action='store_true',help='Use the session-owned offline service for the pinned Clash client')
    parser.add_argument('--loopback-alias',action='append',default=[],help='Resolve this guest hostname to loopback (requires --loopback-network)')
    args = parser.parse_args()
    if args.loopback_alias and not args.loopback_network:
        parser.error('--loopback-alias requires --loopback-network')
    if args.gpu and args.software:
        parser.error('--gpu and --software exclude each other')
    android = args.app.suffix.lower() in ANDROID_SUFFIXES
    if android and args.pinned_clash:
        parser.error('--pinned-clash takes the pinned IPA')
    # Like the iPhone app by default: phone mode and the GPU path. The pinned Clash client keeps
    # the settings its own workflow was measured with.
    phone = not args.no_phone and not args.pinned_clash
    gpu_wanted = args.gpu or (not args.software and not args.pinned_clash)
    with args.app.open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    if args.pinned_clash and digest != PINNED_CLASH_SHA256:
        parser.error('Pinned Clash client checksum does not match')
    if args.versioned_home:
        args.home = args.home / digest
    args.home.mkdir(parents=True, exist_ok=True)
    session = args.out / (time.strftime('%Y%m%d-%H%M%S') + '-' + uuid.uuid4().hex[:6])
    session.mkdir(parents=True)
    print(f'Logs, screenshots and report: {session}', flush=True)
    print('Mouse: touch/drag | Type in guest fields | Ctrl+S: screenshot | Ctrl+R: zip a bug report | '
          'Ctrl+B/F: background/foreground | Esc/close: save and stop', flush=True)
    pygame.display.init()
    pygame.font.init()
    print(f'Display backend: {pygame.display.get_driver()}', flush=True)
    desktop = pygame.display.get_desktop_sizes()[0]
    height = max(400, min(852, int(desktop[1] * 0.8)))
    window = pygame.display.set_mode((round(height * 320 / 568), height), pygame.RESIZABLE)
    pygame.display.set_caption('HydrogenVM — starting app')
    font = pygame.font.Font(None, 24)
    clock = pygame.time.Clock()
    surface, frame = None, None
    pressed = False
    closing = False
    stop_sent = None
    failed = False
    frame_count = 0
    fps, fps_frames, fps_since = 0.0, 0, time.monotonic()
    scheduled = None
    touch_up = None
    if args.tap:
        xy, at = args.tap.split('@')
        scheduled = (*map(float, xy.split(',')), float(at))
    shm_root = Path('/dev/shm') if Path('/dev/shm').is_dir() and os.access('/dev/shm', os.W_OK) else None
    with tempfile.TemporaryDirectory(prefix='hvm-desktop-') as temporary, \
            tempfile.TemporaryDirectory(prefix='hvm-frames-', dir=shm_root) as frames_dir:
        ipc = Path(temporary)
        controls = ipc / 'input.txt'
        controls.touch()
        frame_path = Path(frames_dir) / 'frame.hvf2'
        reader = LiveFrameReader(frame_path)
        with (session / 'runtime.log').open('w') as log, controls.open('a', buffering=1) as control:
            prepare = prepare_android if android else prepare_bundle
            bundle, container, display_name = prepare(args.hvm.resolve(), args.app.resolve(), args.home.resolve(), digest, log)
            repository = Path(__file__).resolve().parent.parent
            commit = subprocess.run(['git', '-C', str(repository), 'rev-parse', 'HEAD'], capture_output=True, text=True)
            dirty = subprocess.run(['git', '-C', str(repository), 'status', '--porcelain'], capture_output=True, text=True)
            with args.hvm.open('rb') as binary:
                engine_digest = hashlib.file_digest(binary, 'sha256').hexdigest()
            details = {
                'app': display_name, 'platform': 'android' if android else 'ios',
                'appSha256': digest, 'ipaSha256': None if android else digest, 'engineSha256': engine_digest,
                'sourceCommit': commit.stdout.strip() if commit.returncode == 0 else None,
                'sourceTreeDirty': bool(dirty.stdout.strip()) if dirty.returncode == 0 else None,
                'sandbox': str(container), 'hostOnly': True, 'phoneMode': phone, 'gpu': gpu_wanted,
            }

            def write_details():
                (session / 'session.json').write_text(json.dumps(details, indent=2) + '\n')

            write_details()

            def engine_command(gpu):
                command = [str(args.hvm.resolve()), 'run', str(bundle), '--home', str(container),
                           '--frame-shm', str(frame_path), '--input-file', str(controls),
                           '--screenshot', str(session / 'final.png'), '--report', str(session / 'report.json')]
                if phone: command.append('--phone')
                if gpu: command.append('--gpu')
                if args.loopback_network: command.append('--loopback-network')
                if args.offline_clash: command.append('--offline-clash')
                for hostname in args.loopback_alias: command += ['--loopback-alias', hostname]
                return command

            audio = DesktopAudio(args.mute, session / 'audio.wav' if args.capture_audio else None)
            inherited = ()
            audio_args = []
            if audio.writer:
                inherited = (audio.writer.fileno(),)
                audio_args = ['--audio-fd', str(inherited[0])]
            gpu_running = gpu_wanted

            def launch(gpu):
                log.flush()
                return subprocess.Popen(engine_command(gpu) + audio_args, stdout=log, stderr=subprocess.STDOUT, pass_fds=inherited)

            try:
                process = launch(gpu_running)
            except Exception:
                audio.close(session / 'audio.json')
                raise
            audio.start()
            started = time.monotonic()

            def send(command):
                if process.poll() is None:
                    control.write(command + '\n')
                    control.flush()

            def stop():
                nonlocal stop_sent, pressed
                if stop_sent is None:
                    if pressed:
                        send('touch 4 0 0')
                        pressed = False
                    send('foreground')
                    send('stop')
                    stop_sent = time.monotonic()

            def kill_processes():
                nonlocal failed
                if process.poll() is None:
                    stop()
                    try:
                        process.wait(timeout=10)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()
                        failed = True

            def save_state():
                if surface:
                    pygame.image.save(surface, session / 'viewer-last.png')

            def close_connections():
                reader.close()
                audio.close(session / 'audio.json')
                pygame.quit()

            def gpu_unavailable():
                try:
                    return '--gpu: no host OpenGL ES' in (session / 'runtime.log').read_text(errors='replace')
                except OSError:
                    return False

            try:
                running = True
                while running:
                    shown = upright_size(frame.width, frame.height, frame.orientation) if frame else (640, 1136)
                    rect = viewport(window.get_size(), shown)
                    for event in pygame.event.get():
                        if event.type == pygame.QUIT or (event.type == pygame.KEYDOWN and event.key == pygame.K_ESCAPE):
                            closing = True
                            stop()
                        elif event.type == pygame.VIDEORESIZE:
                            window = pygame.display.set_mode((max(160, event.w), max(160, event.h)), pygame.RESIZABLE)
                        elif event.type == pygame.KEYDOWN:
                            if event.key == pygame.K_s and event.mod & pygame.KMOD_CTRL and surface:
                                path = session / f'screenshot-{time.time_ns()}.png'
                                pygame.image.save(surface, path)
                                print(f'Saved {path}', flush=True)
                            elif event.key == pygame.K_r and event.mod & pygame.KMOD_CTRL:
                                save_state()
                                log.flush()
                                print(f'Bug report: {write_report_zip(session)}', flush=True)
                            elif event.key == pygame.K_b and event.mod & pygame.KMOD_CTRL:
                                send('background')
                            elif event.key == pygame.K_f and event.mod & pygame.KMOD_CTRL:
                                send('foreground')
                            elif event.key == pygame.K_BACKSPACE:send('backspace')
                            elif event.key in (pygame.K_RETURN,pygame.K_KP_ENTER):send('return')
                        elif event.type == pygame.TEXTINPUT:
                            send('text '+event.text.encode('utf-8').hex())
                        elif event.type == pygame.MOUSEBUTTONDOWN and event.button == 1 and frame and rect.collidepoint(event.pos):
                            pressed = True
                            x, y = point(event.pos, rect, frame)
                            send(f'touch 0 {x} {y}')
                        elif event.type == pygame.MOUSEMOTION and pressed and frame:
                            x, y = point(event.pos, rect, frame)
                            send(f'touch 1 {x} {y}')
                        elif event.type == pygame.MOUSEBUTTONUP and event.button == 1 and pressed and frame:
                            x, y = point(event.pos, rect, frame)
                            send(f'touch 3 {x} {y}')
                            pressed = False
                        elif event.type == pygame.WINDOWFOCUSLOST and pressed:
                            send('touch 4 0 0')
                            pressed = False
                    elapsed = time.monotonic() - started
                    if scheduled and elapsed >= scheduled[2]:
                        x, y, _ = scheduled
                        send(f'touch 0 {x} {y}')
                        # Queue touch-up on the next frames, so UIKit can observe both phases.
                        scheduled = None
                        touch_up = (x, y, elapsed + 0.1)
                    if touch_up and elapsed >= touch_up[2]:
                        send(f'touch 3 {touch_up[0]} {touch_up[1]}')
                        touch_up = None
                    if args.seconds > 0 and elapsed >= args.seconds:
                        stop()
                    latest = reader.poll()
                    if latest:
                        turned = frame is None or is_landscape(latest.orientation) != is_landscape(frame.orientation)
                        frame, surface = latest, upright_surface(latest)
                        frame_count += 1
                        fps_frames += 1
                        if turned:
                            # Keep the window's size, turned to the picture's shape.
                            w, h = window.get_size()
                            if (w > h) != is_landscape(frame.orientation):
                                window = pygame.display.set_mode((h, w), pygame.RESIZABLE)
                    now = time.monotonic()
                    if now - fps_since >= 1:
                        fps, fps_frames, fps_since = fps_frames / (now - fps_since), 0, now
                    code = process.poll()
                    if code == 2 and gpu_running and not args.gpu and frame is None and stop_sent is None and gpu_unavailable():
                        # No host OpenGL ES here: run again with the software renderer.
                        print('No host OpenGL ES on this machine; using the software renderer.', flush=True)
                        gpu_running = False
                        details['gpu'] = False
                        write_details()
                        reader.reset()
                        process = launch(False)
                        started = time.monotonic()
                        code = None
                    if code is not None:
                        pygame.display.set_caption(f'HydrogenVM — stopped ({code}); Ctrl+S screenshot, Ctrl+R bug report, Esc closes')
                        if closing or args.exit_on_stop:
                            running = False
                    elif stop_sent:
                        pygame.display.set_caption('HydrogenVM — saving and stopping…')
                        if time.monotonic() - stop_sent > 10:
                            print('Graceful stop timed out; terminating the host process. Check runtime.log.', flush=True)
                            process.terminate()
                            failed = True
                    else:
                        pygame.display.set_caption(f'HydrogenVM — {display_name} — {fps:.0f} fps | Ctrl+S screenshot | '
                                                   f'Ctrl+R bug report | Ctrl+B/F background/foreground | Esc save/stop')
                    window.fill((18, 20, 28))
                    if surface:
                        rect = viewport(window.get_size(), surface.get_size())
                        scale = pygame.transform.smoothscale if rect.width < surface.get_width() else pygame.transform.scale
                        window.blit(scale(surface, rect.size), rect)
                    else:
                        message = 'Stopped — see runtime.log' if code is not None else 'Waiting for the first frame…'
                        text = font.render(message, True, (220, 225, 235))
                        window.blit(text, (12, 24))
                    pygame.display.flip()
                    clock.tick(60)
            finally:
                kill_processes()
                save_state()
                close_connections()
    print(f'Received {frame_count} live frames; engine exit {process.returncode}. Results: {session}', flush=True)
    return 1 if failed else process.returncode


if __name__ == '__main__':
    raise SystemExit(main())
