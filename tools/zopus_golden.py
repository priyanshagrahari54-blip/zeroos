#!/usr/bin/env python3
"""zopus golden: encode CELT-only Opus test clips with ffmpeg/libopus
(-application lowdelay forces CELT), decode with ffmpeg's reference Opus
decoder and with zopusd, compare raw s16le.

PASS = every clip's zopus output matches the reference with maxd <= 1
(int16 rounding) at 48 kHz output. Lower output rates are decimated inside
libopus vs resampled inside ffmpeg, so the golden compares the 48 kHz path.
"""
import os, struct, subprocess, sys, tempfile

try:
    import imageio_ffmpeg
    FF = imageio_ffmpeg.get_ffmpeg_exe()
except Exception:
    FF = "ffmpeg"

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ZOPUSD = os.path.join(ROOT, "tools", "zopusd")

CLIPS = [
    # (name, lavfi source, channels, sr, frame_duration, extra encode args)
    ("tone48_mono_20ms", "sine=frequency=440:sample_rate=48000:duration=2", 1, 48000, "20", []),
    ("tone48_stereo_20ms", "sine=frequency=440:sample_rate=48000:duration=2", 2, 48000, "20", []),
    ("sweep48_stereo_10ms", "aevalsrc='0.4*sin(2*PI*(200*t+t*t*600))|0.4*sin(2*PI*(260*t+t*t*650))':s=48000:d=3", 2, 48000, "10", []),
    ("noise48_mono_5ms", "anoisesrc=color=pink:sample_rate=48000:duration=2:amplitude=0.5", 1, 48000, "5", []),
    ("mix48_stereo_2ms5", "aevalsrc='0.5*sin(2*PI*300*t)+0.2*sin(2*PI*1710*t)|0.5*sin(2*PI*420*t)+0.2*sin(2*PI*2310*t)':s=48000:d=2", 2, 48000, "2.5", []),
    ("tone16_mono_20ms", "sine=frequency=330:sample_rate=16000:duration=2", 1, 16000, "20", []),
    ("tone24_stereo_10ms", "sine=frequency=500:sample_rate=24000:duration=2", 2, 24000, "10", []),
    ("tone8_mono_20ms", "sine=frequency=220:sample_rate=8000:duration=2", 1, 8000, "20", []),
    ("speechish48_mono_cbr", "anoisesrc=color=white:sample_rate=48000:duration=2:amplitude=0.4", 1, 48000, "20", ["-vbr", "off", "-b:a", "48k"]),
    ("music48_stereo_hq", "aevalsrc='0.5*sin(2*PI*440*t)+0.3*sin(2*PI*660*t)|0.5*sin(2*PI*550*t)+0.3*sin(2*PI*825*t)':s=48000:d=3", 2, 48000, "20", ["-b:a", "128k"]),
]


def run(cmd):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if r.returncode != 0:
        sys.stderr.write(r.stderr.decode()[-2000:])
        raise SystemExit("cmd failed: " + " ".join(cmd[:6]))


def main():
    outdir = os.path.join(tempfile.gettempdir(), "zopus_golden")
    os.makedirs(outdir, exist_ok=True)
    fails = 0

    for name, src, ch, sr, fd, extra in CLIPS:
        opus = os.path.join(outdir, name + ".opus")
        ref = os.path.join(outdir, name + ".ref.pcm")
        mine = os.path.join(outdir, name + ".mine.pcm")

        # 1. encode CELT-only (lowdelay application)
        run([FF, "-y", "-hide_banner", "-loglevel", "error",
             "-f", "lavfi", "-i", src,
             "-c:a", "libopus", "-application", "lowdelay",
             "-frame_duration", fd, "-b:a", "96k",
             "-ar", str(sr), "-ac", str(ch)] + extra + [opus])

        # 2. reference decode at 48 kHz (native opus decoder)
        run([FF, "-y", "-hide_banner", "-loglevel", "error",
             "-i", opus, "-f", "s16le", "-ar", "48000", "-ac", str(ch), ref])

        # 3. our decode at 48 kHz
        run([ZOPUSD, opus, mine, "48000", str(ch)])

        # 4. compare (maxd <= 1)
        a = open(ref, "rb").read()
        b = open(mine, "rb").read()
        n = min(len(a), len(b)) // 2
        if n == 0:
            print(f"FAIL {name}: empty output")
            fails += 1
            continue
        import array
        aa = array.array("h"); aa.frombytes(a[:n * 2])
        bb = array.array("h"); bb.frombytes(b[:n * 2])
        maxd = max(abs(x - y) for x, y in zip(aa, bb))
        lenpen = abs(len(a) - len(b)) // 2
        if maxd <= 1 and lenpen <= 2 * ch:  # small tail rounding ok
            print(f"PASS {name} ({n} samples, maxd={maxd})")
        else:
            print(f"FAIL {name}: maxd={maxd} lenref={len(a)//2} lenmine={len(b)//2}")
            fails += 1

    print("ALL PASS" if fails == 0 else f"{fails} FAILURES")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
