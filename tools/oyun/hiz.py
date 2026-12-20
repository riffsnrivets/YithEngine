#!/usr/bin/env python3
"""Frame rate of the example game on this computer (not part of the gate).

    py -3 tools/oyun/hiz.py [runs]      default 2, about 3 minutes each; leave the computer alone meanwhile

Unpacks the release zip (ciktilar, made by the gate) into an empty folder and lets bot.lua play both levels in
real time: full screen at the desktop's resolution, vsync off, rung 4, no frame cap, and the 2x antialiasing that
LibreQuake's default.cfg asks for (a player gets it from the second start on). The first room is played by the
keys of kosu1.txt. A frame's length is the engine's own frame time (1 to 100 ms: longer ones read 100).
Logs: ciktilar/hiz/*.log
"""
import ctypes
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
import zipfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import paketle  # noqa: E402

LOGS = paketle.OUT / 'hiz'
TIMEOUT = 270
SETTINGS = ['z_autoquality 0', 'z_quality 4', 'vid_vsync 0', 'host_maxfps 1000']
ASK = ['gl_info', 'vid_describecurrentmode', 'z_quality', 'z_autoquality', 'vid_vsync', 'vid_fsaa', 'r_scale', 'host_maxfps', 'sys_throttle']


def foreground():
    pid = ctypes.c_ulong()
    ctypes.windll.user32.GetWindowThreadProcessId(ctypes.windll.user32.GetForegroundWindow(), ctypes.byref(pid))
    return pid.value


def play(number):
    game = paketle.define('ZERO_DEFAULT_GAME')
    package = paketle.OUT / ('yith_ornek_%s.zip' % paketle.define('ZERO_ENGINE_VERSION'))
    keys = (HERE / 'kosu1.txt').read_text('utf-8')
    keys = keys[:keys.index('echo ADIM can')]
    with tempfile.TemporaryDirectory(prefix='yith hiz ', ignore_cleanup_errors=True) as tmp:
        folder = Path(tmp)
        with zipfile.ZipFile(package) as z:
            z.extractall(folder)
        scripts = folder / game / 'scripts/server'
        (scripts / 'main.lua').rename(scripts / 'oyun.lua')
        (scripts / 'main.lua').write_bytes((HERE / 'hiz_main.lua').read_bytes())
        (scripts / 'bot.lua').write_bytes((HERE / 'bot.lua').read_bytes())
        # host_framerate 0: from here on a frame is as long as it really took
        (folder / game / 'hiz.txt').write_text('\n'.join(
            SETTINGS + [keys] + SETTINGS + ['wait 5'] + ASK + ['z_benchstages 256', 'wait 60', 'host_framerate 0', 'wait 60',
                                            'impulse 200', 'wait 100000000', '']), 'utf-8')
        log = folder / 'qconsole.log'
        p = subprocess.Popen([folder / 'yith.exe', '-current', '-fsaa', '2', '-nosplash', '-nomouse', '-condebug', '+z_script', 'hiz.txt'], cwd=folder)
        began, seen, front, size, grew = time.monotonic(), 0, 0, 0, time.monotonic()
        try:
            while p.poll() is None and time.monotonic() - began < TIMEOUT:
                time.sleep(1)
                seen += 1
                front += foreground() == p.pid
                with open(log, 'rb') if log.is_file() else open(os.devnull, 'rb') as f:
                    f.seek(0, 2)
                    if f.tell() != size:
                        size, grew = f.tell(), time.monotonic()
                    f.seek(max(0, f.tell() - 4096))
                    tail = f.read()
                where = re.findall(rb'^OLC saniye \d+ (yer .*?) can .*(dusman \d+)', tail, re.M)[-5:]
                if len(where) == 5 and len(set(where)) == 1:      # 20 seconds in one place
                    break
                if any(s in tail for s in (b'OLC bitti', b'takildi', b'Host_Error')) or time.monotonic() - grew > 20:
                    break
        finally:
            if p.poll() is None:
                p.terminate()
            p.wait()
        text = log.read_text('utf-8', 'replace') if log.is_file() else ''
    LOGS.mkdir(parents=True, exist_ok=True)
    (LOGS / ('kosu%d.log' % number)).write_text(text, 'utf-8')
    print('koşu %d: pencere %d saniyenin %d saniyesinde öndeydi' % (number, seen, front), flush=True)
    if 'OLC bitti' not in text:
        raise SystemExit('koşu %d bitmedi, günlük: %s\n%s' % (number, LOGS / ('kosu%d.log' % number), '\n'.join(
            s[:200] for s in text.splitlines()[-6:])))
    return text


def line(name, ms):
    slow = sorted(ms, reverse=True)[:max(1, len(ms) // 100)]
    print('  %-16s %6d kare %6.1f sn  ortalama %6.1f kare/sn  en yavaş %%1 %6.1f kare/sn (sınırı %.1f ms)  en uzun %.1f ms  16,7 ms üstü %d'
          % (name, len(ms), sum(ms) / 1000, 1000 * len(ms) / sum(ms), 1000 * len(slow) / sum(slow), slow[-1], slow[0], sum(m > 16.7 for m in ms)))


def main():
    sys.stdout.reconfigure(encoding='utf-8')
    for number in range(1, int(sys.argv[1]) + 1 if len(sys.argv) > 1 else 3):
        text = play(number)
        for level in ('oda1', 'oda2'):
            frames = [float(v) for part in re.findall(r'^KARE %s (.*)' % level, text, re.M) for v in part.split()]
            line(level, [abs(v) for v in frames])
            line(level + ' çatışma', [-v for v in frames if v < 0])


if __name__ == '__main__':
    main()
