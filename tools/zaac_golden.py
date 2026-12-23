#!/usr/bin/env python3
"""zaac golden compare: encode a deterministic WAV to AAC-LC with ffmpeg,
decode to s16le with ffmpeg AND with zaacd, then compare after finding the
best integer alignment offset (encoder priming delay)."""
import array, math, os, struct, subprocess, sys

FF = "/usr/local/lib/python3.11/dist-packages/imageio_ffmpeg/binaries/ffmpeg-linux-x86_64-v9.0.2"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TMP = "/tmp/zgold"
os.makedirs(TMP, exist_ok=True)

def gen_wav(path, secs=2.0, sr=44100, ch=2, kind="tone"):
    n = int(secs * sr)
    frames = []
    for i in range(n):
        t = i / sr
        if kind == "tone":
            l = 0.5 * math.sin(2 * math.pi * 440 * t)
            r = 0.5 * math.sin(2 * math.pi * 623 * t)
        elif kind == "sweep":
            f = 100 + 3000 * t / secs
            l = 0.6 * math.sin(2 * math.pi * f * t)
            r = 0.6 * math.sin(2 * math.pi * (f * 1.5) * t)
        elif kind == "noise":
            # deterministic pseudo-noise
            v = ((i * 1103515245 + 12345) >> 16) & 0x7fff
            w = ((i * 22695477 + 1) >> 16) & 0x7fff
            l = (v / 32768.0) - 0.5
            r = (w / 32768.0) - 0.5
        else:
            l = r = 0.0
        frames.append(int(max(-1, min(1, l)) * 32767))
        frames.append(int(max(-1, min(1, r)) * 32767))
    data = array.array('h', frames).tobytes()
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt ")
        f.write(struct.pack("<IHHIIHH", 16, 1, ch, sr, sr * ch * 2, ch * 2, 16))
        f.write(b"data" + struct.pack("<I", len(data)))
        f.write(data)

def run(cmd):
    r = subprocess.run(cmd, capture_output=True)
    if r.returncode != 0:
        print("FAIL:", " ".join(cmd))
        print(r.stderr.decode()[-2000:])
        sys.exit(1)
    return r

def main():
    kinds = sys.argv[1:] or ["tone", "sweep", "noise"]
    for kind in kinds:
        wav = f"{TMP}/{kind}.wav"
        aac = f"{TMP}/{kind}.aac"
        ref = f"{TMP}/{kind}.ref.pcm"
        out = f"{TMP}/{kind}.zaac.pcm"
        gen_wav(wav, kind=kind)
        run([FF, "-y", "-i", wav, "-c:a", "aac", "-profile:a", "aac_low",
             "-b:a", "128k", "-ar", "44100", "-ac", "2", aac])
        run([FF, "-y", "-i", aac, "-f", "s16le", "-acodec", "pcm_s16le", ref])
        run([os.path.join(ROOT, "tools", "zaacd"), aac, out])
        refd = open(ref, "rb").read()
        outd = open(out, "rb").read()
        ra = array.array('h'); ra.frombytes(refd)
        oa = array.array('h'); oa.frombytes(outd)
        best = None
        for off in range(0, 4096):
            # compare oa[off ..] against ra[0 ..]
            n = min(len(oa) - off, len(ra))
            if n < 4096: break
            if off % 64 == 0 or off < 64:
                s = 0
                m = 0
                for i in range(0, n, 7):  # sparse for speed
                    d = oa[off + i] - ra[i]
                    s += d * d
                    if abs(d) > m: m = abs(d)
                score = s / (n // 7 + 1)
                if best is None or score < best[0]:
                    best = (score, off, m, n)
        score, off, m, n = best
        # full-diff at best offset
        diff = 0
        maxd = 0
        for i in range(n):
            d = abs(oa[off + i] - ra[i])
            if d: diff += 1
            if d > maxd: maxd = d
        print(f"{kind}: best_off={off} rmse2={score:.1f} maxd={maxd} "
              f"diffs={diff}/{n} ({100.0*diff/n:.3f}%) -> "
              + ("PASS (bit-exact +/-1 LSB)" if maxd <= 1 else "FAIL"))
        if maxd > 1:
            return 1
    return 0

if __name__ == "__main__":
    sys.exit(main())
