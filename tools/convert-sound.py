#!/usr/bin/env python3
"""Convert an audio file into what the firmware plays: 22050 Hz, mono, 16-bit WAV.

The level is raised so the loudest point is at -1 dBFS (the board's speaker is
small, so quiet files sound very quiet), silence at the end is trimmed and a
short fade is added. Needs macOS's afconvert for decoding.

    tools/convert-sound.py input.mp3 assets/startup.wav
"""
import math, os, struct, subprocess, sys, tempfile, wave

RATE, PEAK_DB, SILENCE_DB, FADE_S = 22050, -1.0, -50.0, 0.15

src, dst = sys.argv[1], sys.argv[2]
with tempfile.TemporaryDirectory() as tmp:
    raw = os.path.join(tmp, "raw.wav")
    subprocess.run(["afconvert", "-f", "WAVE", "-d", f"LEI16@{RATE}", "-c", "1", src, raw], check=True)
    with wave.open(raw) as w:
        n = w.getnframes()
        s = list(struct.unpack("<%dh" % n, w.readframes(n)))

th = 32768 * 10 ** (SILENCE_DB / 20)
end = n - next(i for i, x in enumerate(reversed(s)) if abs(x) > th)
end = min(n, end + int(FADE_S * RATE))
s = s[:end]
gain = 32767 * 10 ** (PEAK_DB / 20) / max(1, max(abs(x) for x in s))
fade = int(FADE_S * RATE)
out = []
for i, x in enumerate(s):
    f = min(1.0, (len(s) - i) / fade)
    out.append(max(-32768, min(32767, int(round(x * gain * f)))))
with wave.open(dst, "wb") as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(RATE)
    w.writeframes(struct.pack("<%dh" % len(out), *out))
print(f"{dst}: {len(out) / RATE:.2f} s, gain {20 * math.log10(gain):+.1f} dB, {os.path.getsize(dst) // 1024} KB")
