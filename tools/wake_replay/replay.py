#!/usr/bin/env python3
"""Play recordings through the watch's wake word setup inside Espressif's QEMU. See README.md.

  python3 replay.py --qemu path/to/qemu-system-xtensa --rom path/to/share/qemu --gains 1,4,16 note.PCM hiesp.h
Clips are raw 16 kHz 16-bit mono PCM, or an esp-sr test header (samples/hiesp.h). Nothing is uploaded."""
import argparse, os, re, struct, subprocess, sys, threading

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD = os.path.join(HERE, '.pio', 'build', 'replay')
MODEL = os.path.join(HERE, '..', '..', 'models', 'srmodels_hiesp.bin')
MODES = {'firmware': 0, 'agc': 1, 'raw': 2}

def load(path):
    data = open(path, 'rb').read()
    if path.endswith('.h'):
        data = bytes(int(v, 16) for v in re.findall(rb'0x([0-9a-fA-F]{2})', data))
    return data[:len(data) // 2 * 2]

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('clips', nargs='+')
    ap.add_argument('--qemu', required=True)
    ap.add_argument('--rom', help='QEMU share directory (-L)')
    ap.add_argument('--gains', default='1')
    ap.add_argument('--mode', default='firmware', choices=MODES)
    ap.add_argument('--timeout', type=int, default=600)
    a = ap.parse_args()
    gains = [float(g) for g in a.gains.split(',')]
    jobs = [(i, MODES[a.mode], g) for i in range(len(a.clips)) for g in gains]
    off = 8 + len(a.clips) * 40 + len(jobs) * 12
    table = blob = b''
    for path in a.clips:
        d = load(path)
        table += struct.pack('<32sII', os.path.basename(path).encode()[:31], off + len(blob), len(d) // 2)
        blob += d + b'\0' * (len(d) % 4)
    image = struct.pack('<II', len(a.clips), len(jobs)) + table + b''.join(struct.pack('<IIf', *j) for j in jobs) + blob
    clips_bin, flash = os.path.join(BUILD, 'clips.bin'), os.path.join(BUILD, 'flash.bin')
    open(clips_bin, 'wb').write(image)
    pio = os.environ.get('PLATFORMIO_CORE_DIR', os.path.expanduser('~/.platformio'))
    py = os.path.join(pio, 'penv', 'Scripts' if os.name == 'nt' else 'bin', 'python')
    env = dict(os.environ, PYTHONPATH=os.path.join(pio, 'packages', 'tool-esptoolpy'))
    b = lambda n: os.path.join(BUILD, n)
    subprocess.check_call([py, '-m', 'esptool', '--chip', 'esp32s3', 'merge-bin', '-o', flash, '--pad-to-size', '16MB',
                           '--flash-mode', 'dio', '--flash-size', '16MB', '0x0', b('bootloader.bin'), '0x8000', b('partitions.bin'),
                           '0x10000', b('firmware.bin'), '0x400000', MODEL, '0x500000', clips_bin], env=env, stdout=subprocess.DEVNULL)
    cmd = [a.qemu] + (['-L', a.rom] if a.rom else []) + ['-nographic', '-machine', 'esp32s3', '-m', '8M',
                                                         '-drive', f'file={flash},if=mtd,format=raw']
    p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    timer = threading.Timer(a.timeout, p.kill); timer.start()
    done = False
    for raw in p.stdout:
        line = raw.decode(errors='replace').rstrip()
        if line.startswith(('RESULT', 'CFG')):
            print(line, flush=True)
        if 'REPLAY DONE' in line:
            done = True
            break
        if 'Guru Meditation' in line or 'abort()' in line:
            print(line)
            break
    timer.cancel(); p.kill()
    if not done:
        sys.exit('replay did not finish (crash or timeout)')

if __name__ == '__main__':
    main()
