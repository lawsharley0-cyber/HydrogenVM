#!/usr/bin/env python3
"""Drive an actual guest termination timeout; a timed stop must not mask failure."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--hvm', type=Path, required=True)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix='hvm-watchdog-') as directory:
        out = Path(directory)
        subprocess.run([sys.executable, str(root / 'tools/ios_build.py'), 'app',
                        '--name', 'ShutdownWatchdog', '--out', str(out),
                        str(root / 'tests/ios/apps/shutdown_watchdog/main.m')], check=True, cwd=root)
        report = out / 'report.json'
        result = subprocess.run([str(args.hvm.resolve()), 'run', str(out / 'ShutdownWatchdog.app'),
            '--home', str(out / 'home'), '--run-for', '1', '--graceful', '--report', str(report)],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=25, cwd=root)
        record = json.loads(report.read_text())
        required = ['WATCHDOG_READY', 'WATCHDOG_TERMINATION_ENTERED']
        if (any(marker not in result.stdout for marker in required) or
            result.returncode != 70 or record.get('exitStatus') != 70 or record.get('crashed') is not True or
            record.get('closedLate') is not True or 'watchdog' not in record.get('crashReport', '').lower()):
            print(result.stdout)
            print('FAIL termination watchdog must produce host/report status 70 and a recorded crash;',
                  'actual', result.returncode, record.get('exitStatus'), record.get('crashed'))
            return 1
        print('ok actual guest saving watchdog cannot be masked by timed-stop success')

        # A game that is still loading: closing it is not a crash (nothing was being saved), and
        # leaving it is not forgotten. See the cases in shutdown_loading/main.m.
        subprocess.run([sys.executable, str(root / 'tools/ios_build.py'), 'app',
                        '--name', 'ShutdownLoading', '--out', str(out),
                        str(root / 'tests/ios/apps/shutdown_loading/main.m')], check=True, cwd=root)

        def loading(case, *options):
            report = out / f'loading-{case or "launch"}.json'
            started = time.monotonic()
            result = subprocess.run([str(args.hvm.resolve()), 'run', str(out / 'ShutdownLoading.app'),
                '--home', str(out / f'home-{case or "launch"}'), '--graceful', '--report', str(report),
                *options, *(['--', case] if case else [])],
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=25, cwd=root)
            return result, json.loads(report.read_text()), time.monotonic() - started

        def expect(name, result, record, passed):
            if passed and record.get('crashed') is False and record.get('closedLate') is False:
                print('ok', name)
                return True
            print(result.stdout)
            print('FAIL', name + '; actual', result.returncode, record.get('exitStatus'), record.get('crashed'))
            return False

        ok = True
        result, record, seconds = loading('', '--run-for', '1')
        ok &= expect('an app closed while it launches stops at once, without a crash report', result, record,
                     'LOADING_STARTED' in result.stdout and 'LOADING_TERMINATION_ENTERED' not in result.stdout and
                     'still loading and never took the stop request' in result.stdout and seconds < 5)
        result, record, _ = loading('after-launch', '--run-for', '1')
        ok &= expect('a busy loading loop is closed by the watchdog, without a crash report', result, record,
                     'LOADING_AFTER_LAUNCH' in result.stdout and 'LOADING_TERMINATION_ENTERED' not in result.stdout and
                     'busy (still loading) and never took the stop request' in result.stdout)
        result, record, _ = loading('leave', '--lifecycle', 'bg@0.4,fg@2', '--run-for', '3')
        order = [result.stdout.find(marker) for marker in
                 ('LAUNCHED', 'ENTERED_BACKGROUND', 'ENTERED_FOREGROUND', 'LOADING_TERMINATION_ENTERED')]
        ok &= expect('an app the player leaves while it launches is paused, and resumes on return', result, record,
                     -1 not in order and order == sorted(order))
        return 0 if ok else 1

if __name__ == '__main__':
    raise SystemExit(main())
