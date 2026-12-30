#!/usr/bin/env python3
"""Runs a folder of Android games, three at a time, and says which of them show a picture.

  python3 tools/android_free_games.py --apks <folder of .apk> --work <folder outside the repo> [--hvm build/hvm] [--seconds 9] [id ...]

Needs Pillow. The games stay out of the repo; docs/HANDOFF_ASTRA.md lists the free ones used so far.
"""
import argparse, concurrent.futures, json, pathlib, subprocess, sys

a = argparse.ArgumentParser()
a.add_argument('--apks', type=pathlib.Path, required=True)
a.add_argument('--work', type=pathlib.Path, required=True)
a.add_argument('--hvm', type=pathlib.Path, default=pathlib.Path('build/hvm'))
a.add_argument('--seconds', type=int, default=9)
a.add_argument('ids', nargs='*')
o = a.parse_args()
hvm = str(o.hvm.resolve())


def call(args, log, limit):
    with open(log, 'w') as out:
        try:
            subprocess.run([hvm, *map(str, args)], stdout=out, stderr=subprocess.STDOUT, timeout=limit)
        except subprocess.TimeoutExpired:
            out.write('\nstopped: took too long\n')


def one(name):
    d, lib = o.work / 'runs' / name, o.work / 'lib' / name
    for p in (d / 'home', lib):
        p.mkdir(parents=True, exist_ok=True)
    for old in ('r.json', 's.png'):   # not the run before this one
        (d / old).unlink(missing_ok=True)
    if not list(lib.glob('*/*.app')):
        call(['import', o.apks / f'{name}.apk', lib], d / 'import.txt', 60)
    apps = list(lib.glob('*/*.app'))
    if not apps:
        return name, False, 'not imported'
    # Without --keep-going: the phone stops at a missing function too.
    call(['run', apps[0], '--gpu', '--home', d / 'home', '--run-for', o.seconds, '--graceful',
          '--report', d / 'r.json', '--screenshot', d / 's.png'], d / 'log.txt', o.seconds + 20)
    log = (d / 'log.txt').read_text(errors='replace').splitlines()
    try:
        r = json.loads((d / 'r.json').read_text())
    except (OSError, ValueError):
        return name, False, 'NO REPORT (hvm crashed or never ended): ' + ' '.join(log[-2:])[-200:]
    colours = 0
    try:
        from PIL import Image
        colours = len(Image.open(d / 's.png').convert('RGB').resize((64, 64)).getcolors(5000) or [])
    except OSError:
        pass
    ok = not r.get('crashed') and not r.get('loadError') and colours > 8
    why = [l for l in log if 'HydrogenVM error' in l or 'Missing' in l or 'hvm:error' in l]
    return name, ok, f'colours={colours} ' + ('' if ok else (why or log[-1:] or [''])[0][:240])


names = o.ids or sorted(p.stem for p in o.apks.glob('*.apk'))
if not names:
    sys.exit('no .apk in that folder')
good = 0
with concurrent.futures.ThreadPoolExecutor(3) as pool:
    for name, ok, why in pool.map(one, names):
        good += ok
        print(f"{'OK ' if ok else 'BAD'} {name:45} {why}", flush=True)
print(f'{good} of {len(names)} show a picture')
