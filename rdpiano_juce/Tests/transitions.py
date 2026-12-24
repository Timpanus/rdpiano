"""Renders patch / tune / effect / volume changes through the real plugin
(plugin_host --at) and measures clicks, continuity and hung notes.

usage: python transitions.py HOST OUTDIR
"""
import struct, subprocess, sys, os
import numpy as np

HOST, OUT = sys.argv[1], sys.argv[2]
os.makedirs(OUT, exist_ok=True)
TPQ, TEMPO = 960, 500000  # 1 beat = 0.5 s -> 1920 ticks per second


def write_mid(path, events):
    """events: (time_s, bytes)"""
    events = sorted(events, key=lambda e: e[0])
    trk = bytearray(b'\x00\xff\x51\x03' + TEMPO.to_bytes(3, 'big'))
    last = 0
    for t, msg in events:
        tick = round(t * 1920)
        d = tick - last
        last = tick
        v = bytearray([d & 0x7f])
        d >>= 7
        while d:
            v.insert(0, 0x80 | (d & 0x7f))
            d >>= 7
        trk += v + bytes(msg)
    trk += b'\x00\xff\x2f\x00'
    with open(path, 'wb') as f:
        f.write(b'MThd' + struct.pack('>IHHH', 6, 0, 1, TPQ))
        f.write(b'MTrk' + struct.pack('>I', len(trk)) + trk)


def chord(t0, t1, keys=(48, 60, 64, 67), vel=90):
    ev = []
    for k in keys:
        ev.append((t0, [0x90, k, vel]))
        ev.append((t1, [0x80, k, 0]))
    return ev


def read_wav(path):
    import wave
    with wave.open(path) as w:
        n, sr = w.getnframes(), w.getframerate()
        raw = w.readframes(n)
    a = np.frombuffer(raw, dtype=np.uint8).reshape(-1, 3)
    x = (a[:, 0].astype(np.int32) | (a[:, 1].astype(np.int32) << 8) |
         (a[:, 2].astype(np.int32) << 16))
    x = np.where(x >= 1 << 23, x - (1 << 24), x).astype(np.float64) / (1 << 23)
    return x.reshape(-1, 2)[:, 0], sr


def db(v):
    return 20 * np.log10(v) if v > 0 else -999.0


def rms(x, sr, t0, t1):
    a, b = int(t0 * sr), int(t1 * sr)
    return db(np.sqrt(np.mean(x[a:b] ** 2))) if b > a else -999.0


def click(x, sr, t, ref0, ref1, fade=False):
    """largest 2nd difference after t, relative to the largest in a reference
    window (dB; > ~6 dB = an audible step). fade=True: only up to the
    quietest millisecond within 100 ms (the fade-out and the silent switch,
    not the new attack); otherwise the next 30 ms."""
    d2 = np.abs(np.diff(x, 2))
    a = int(t * sr)
    end = a + int(0.03 * sr)
    if fade:
        ms = int(sr / 1000)
        pk = [np.abs(x[a + k * ms:a + (k + 1) * ms]).max() for k in range(100)]
        end = a + (int(np.argmin(pk)) + 1) * ms
    near = d2[a:end].max()
    ref = d2[int(ref0 * sr):int(ref1 * sr)].max()
    return db(near / ref) if ref > 0 else 999.0


def pitch(x, sr, t0, t1, f_lo, f_hi):
    a, b = int(t0 * sr), int(t1 * sr)
    seg = x[a:b] * np.hanning(b - a)
    n = 1 << 20
    sp = np.abs(np.fft.rfft(seg, n))
    f = np.fft.rfftfreq(n, 1 / sr)
    m = (f > f_lo) & (f < f_hi)
    i = np.argmax(sp * m)
    y0, y1, y2 = np.log(sp[i - 1:i + 2])
    p = 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2)
    return f[i] + p * (f[1] - f[0])


def run(name, events, actions, extra=(), block=256):
    mid = os.path.join(OUT, name + '.mid')
    wav = os.path.join(OUT, name + '.wav')
    write_mid(mid, events)
    cmd = [HOST, mid, '--block', str(block), '--rate', '48000', '--tail', '2',
           '--out', wav] + list(extra)
    for t, a in actions:
        cmd += ['--at', str(t), a]
    r = subprocess.run(cmd, capture_output=True, text=True)
    res = [l for l in r.stdout.splitlines() if l.startswith(('RESULT', 'alloc', 'WARN', 'active patch'))]
    x, sr = read_wav(wav)
    return x, sr, res


rows = []
lat = 0.003  # plugin latency, so windows start after the change is audible

# A: keys held through patch changes (20 -> 32 kHz -> MK-80 -> back)
x, sr, res = run('A_held_patch', chord(0.1, 4.0),
                 [(1.5, 'program=3'), (2.5, 'program=8'), (3.2, 'program=0')])
rows.append(('A held keys, patch 0->3->8->0', res,
             'RMS 1.0-1.4 s %.1f | after 3: %.1f | after 8: %.1f | after 0: %.1f | 4.5-5 s %.1f dB' % (
                 rms(x, sr, 1.0, 1.4), rms(x, sr, 1.65, 2.4), rms(x, sr, 2.65, 3.1),
                 rms(x, sr, 3.35, 3.9), rms(x, sr, 5.0, 5.5)),
             'click in fade-out/switch: %s dB' % ', '.join(
                 '%.1f' % click(x, sr, t + lat, 1.0, 1.4, True) for t in (1.5, 2.5, 3.2))))

# B: notes held only by the pedal through a patch change, then pedal up
ev = chord(0.1, 0.5) + [(0.05, [0xB0, 64, 127]), (3.5, [0xB0, 64, 0])]
x, sr, res = run('B_pedal_patch', ev, [(1.5, 'program=6')])
rows.append(('B pedal-held notes, patch 0->6, pedal up 3.5 s', res,
             'RMS 1.0-1.4 %.1f | 1.7-3.4 %.1f | 4.5-5 %.1f dB' % (
                 rms(x, sr, 1.0, 1.4), rms(x, sr, 1.7, 3.4), rms(x, sr, 4.5, 5.0)),
             'click at change %.1f dB' % click(x, sr, 1.5 + lat, 1.0, 1.4, True)))

# C: master tune while a note is held (A3 = 220 Hz nominal)
# (chorus off: its pitch modulation skews the pitch measurement)
x, sr, res = run('C_tune', chord(0.1, 4.0, keys=(57,)),
                 [(1.5, 'tune=32767'), (2.75, 'tune=-32768')],
                 extra=['--set', 'Chorus Enabled=0'])
f0 = pitch(x, sr, 0.6, 1.4, 200, 240)
f1 = pitch(x, sr, 1.8, 2.6, 200, 240)
f2 = pitch(x, sr, 3.1, 3.9, 200, 240)
rows.append(('C held A3, tune +max (446 Hz, +15.6 c) then -max (438 Hz, -15.7 c)', res,
             'pitch %.3f -> %.3f (%+.1f cents) -> %.3f Hz (%+.1f cents)' % (
                 f0, f1, 1200 * np.log2(f1 / f0), f2, 1200 * np.log2(f2 / f0)),
             'RMS after changes %.1f, %.1f dB; clicks %.1f, %.1f dB' % (
                 rms(x, sr, 1.65, 2.6), rms(x, sr, 2.9, 3.9),
                 click(x, sr, 1.5 + lat, 1.0, 1.4, True), click(x, sr, 2.75 + lat, 1.0, 1.4, True))))

# D: chorus switched off while sounding, on again 2 s later in silence
x, sr, res = run('D_chorus', chord(0.1, 1.0),
                 [(0.6, 'Chorus Enabled=0'), (3.0, 'Chorus Enabled=1')])
rows.append(('D chorus off at 0.6 s (sounding), on at 3.0 s (silent)', res,
             'RMS 3.0-3.5 s after re-enable: %.1f dB (stale chorus audio would show here)' % rms(x, sr, 3.0, 3.5),
             'click at off %.1f dB' % click(x, sr, 0.6 + lat, 0.3, 0.55)))

# E: phaser on while sounding, off, on again in silence
x, sr, res = run('E_phaser', chord(0.1, 1.0),
                 [(0.3, 'EFX Enabled=1'), (0.7, 'EFX Enabled=0'), (3.0, 'EFX Enabled=1')])
rows.append(('E phaser on 0.3 s, off 0.7 s, on 3.0 s (silent)', res,
             'RMS 3.0-3.5 s after re-enable: %.1f dB' % rms(x, sr, 3.0, 3.5),
             'clicks at on/off %.1f, %.1f dB' % (click(x, sr, 0.3 + lat, 0.15, 0.29),
                                                 click(x, sr, 0.7 + lat, 0.45, 0.69))))

# F: volume jumps
x, sr, res = run('F_volume', chord(0.1, 3.0),
                 [(1.0, 'Volume=0.2'), (1.5, 'Volume=1'), (2.0, 'Volume=0')])
rows.append(('F volume 1 -> 0.2 -> 1 -> 0', res,
             'RMS 0.6-0.95 %.1f | 1.1-1.45 %.1f | 2.1-2.5 %.1f dB' % (
                 rms(x, sr, 0.6, 0.95), rms(x, sr, 1.1, 1.45), rms(x, sr, 2.1, 2.5)),
             'clicks at jumps %s dB' % ', '.join(
                 '%.1f' % click(x, sr, t, 0.6, 0.95) for t in (1.0, 1.5, 2.0))))

# G: rapid patch changes (faster than the fade), keys held
acts = [(1.0 + 0.004 * i, 'program=%d' % (i % 16)) for i in range(40)]
x, sr, res = run('G_rapid', chord(0.1, 3.0), acts, block=64)
rows.append(('G 40 patch changes 4 ms apart (block 64)', res,
             'RMS 1.6-2.9 s %.1f dB, 3.5-4 s %.1f dB' % (rms(x, sr, 1.6, 2.9), rms(x, sr, 3.5, 4.0)), ''))

# H: phaser on, patch change (to the 32 kHz harpsichord) while keys are held:
# the switch must happen (the phaser's output never returns exactly to 0)
x, sr, res = run('H_phaser_patch', chord(0.1, 4.0),
                 [(0.05, 'EFX Enabled=1'), (1.5, 'program=3')])
rows.append(('H phaser on, keys held, patch 0->3', res,
             'RMS 1.0-1.4 %.1f | 1.6-2.0 %.1f (silence here = switch never happened) dB' % (
                 rms(x, sr, 1.0, 1.4), rms(x, sr, 1.6, 2.0)),
             'click in fade-out/switch %.1f dB' % click(x, sr, 1.5 + lat, 1.0, 1.4, True)))

# I: notes held by the sostenuto pedal through a patch change, then lifted
ev = chord(0.1, 0.6) + [(0.4, [0xB0, 66, 127]), (3.0, [0xB0, 66, 0])]
ev += [(0.8 + 0.1 * i, [0x90, 72 + i, 70]) for i in range(5)]
ev += [(0.85 + 0.1 * i, [0x80, 72 + i, 0]) for i in range(5)]
x, sr, res = run('I_sostenuto_patch', ev, [(1.5, 'program=6')])
rows.append(('I sostenuto-held chord, patch 0->6 at 1.5 s, pedal up 3.0 s', res,
             'RMS 1.0-1.4 %.1f | 1.7-2.9 %.1f (must sound) | 4.0-4.5 %.1f dB' % (
                 rms(x, sr, 1.0, 1.4), rms(x, sr, 1.7, 2.9), rms(x, sr, 4.0, 4.5)),
             'click at change %.1f dB' % click(x, sr, 1.5 + lat, 1.0, 1.4, True)))

# J: MIDI program changes (3 = harpsichord, then a burst ending on 21 = 5)
ev = chord(0.1, 3.0) + [(1.0, [0xC0, 3])] + [(2.0 + 0.002 * i, [0xC0, p]) for i, p in enumerate((9, 12, 21))]
x, sr, res = run('J_midi_program', ev, [])
rows.append(('J MIDI program change 3 at 1.0 s, burst 9/12/21 at 2.0 s (21 wraps to 5)', res,
             'RMS 1.2-1.9 %.1f | 2.2-2.9 %.1f dB' % (rms(x, sr, 1.2, 1.9), rms(x, sr, 2.2, 2.9)), ''))

# K: patch levelling (Piano 1 trim -8.17 dB)
xs = []
for lv in ('0', '1'):
    x, sr, res = run('K_level' + lv, chord(0.1, 1.5), [], extra=['--set', 'Level Patches=' + lv])
    xs.append(rms(x, sr, 0.2, 1.4))
rows.append(('K Level Patches on Piano 1 (expected -8.17 dB)', res,
             'off %.2f dB, on %.2f dB: difference %+.2f dB' % (xs[0], xs[1], xs[1] - xs[0]), ''))

# L: keys and pedal held through firmware switches (MKS-20 patches run on the
# RD-1000 firmware, MK-80 patches on the MK-80's own)
ev = chord(0.1, 4.2) + [(0.05, [0xB0, 64, 127]), (4.0, [0xB0, 64, 0])]
x, sr, res = run('L_firmware_switch', ev,
                 [(1.5, 'program=12'), (2.5, 'program=1'), (3.3, 'program=14')])
rows.append(('L held keys + pedal, patch 0->12 (MK-80 fw)->1 (RD fw)->14 (MK-80 fw)', res,
             'RMS 1.0-1.4 %.1f | 1.7-2.4 %.1f | 2.7-3.2 %.1f | 3.5-3.9 %.1f | 5.5-6 %.1f dB' % (
                 rms(x, sr, 1.0, 1.4), rms(x, sr, 1.7, 2.4), rms(x, sr, 2.7, 3.2),
                 rms(x, sr, 3.5, 3.9), rms(x, sr, 5.5, 6.0)),
             'click in fade-out/switch: %s dB' % ', '.join(
                 '%.1f' % click(x, sr, t + lat, 1.0, 1.4, True) for t in (1.5, 2.5, 3.3))))

# M: MK-80 tone settings (A. Piano 1): level while held, decay after release
ev = chord(0.3, 1.0)
out = []
for label, sets in (('default', []), ('Tightness 32', ['MK-80 Tightness=1']),
                    ('Body 32', ['MK-80 Body=1']), ('Brightness 32', ['MK-80 Brightness=1']),
                    ('Punch 0', ['MK-80 Punch=0']), ('Punch 32', ['MK-80 Punch=1'])):
    extra = []
    for st in sets:
        extra += ['--set', st]
    x, sr, res = run('M_tone_' + label.replace(' ', ''), ev, [(0.0, 'program=12')], extra=extra)
    out.append('%s: held %.1f, +60 ms after release %.1f dB' % (
        label, rms(x, sr, 0.4, 0.95), rms(x, sr, 1.06, 1.12)))
rows.append(('M MK-80 tone settings on A. Piano 1', res, ' | '.join(out[:3]), ' | '.join(out[3:])))

# N: tone settings changed while keys are held (sent straight to CPU-B)
x, sr, res = run('N_tone_live', chord(0.1, 3.0),
                 [(0.0, 'program=8'), (1.0, 'MK-80 Body=1'), (1.5, 'MK-80 Stretch=0.5'),
                  (2.0, 'MK-80 Punch=1')])
rows.append(('N MK-80 Body/Stretch/Punch changed while keys held', res,
             'RMS 0.5-0.95 %.1f | 1.1-1.45 %.1f | 2.1-2.9 %.1f | 4-4.5 %.1f dB' % (
                 rms(x, sr, 0.5, 0.95), rms(x, sr, 1.1, 1.45), rms(x, sr, 2.1, 2.9), rms(x, sr, 4.0, 4.5)),
             'clicks %s dB' % ', '.join('%.1f' % click(x, sr, t + lat, 0.5, 0.95) for t in (1.0, 1.5, 2.0))))

for name, res, a, b in rows:
    print(name)
    print('   ', ' | '.join(res))
    print('   ', a)
    if b:
        print('   ', b)
