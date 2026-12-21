#!/usr/bin/env python3
"""zvpx golden: encode VP8 test clips with ffmpeg/libvpx, decode with the
libvpx reference decoder and with zvpxd, compare raw I420 byte-exact.

PASS = every clip's zvpx output == ffmpeg reference decode.
"""
import os, subprocess, sys, tempfile

FF = None
try:
    import imageio_ffmpeg
    FF = imageio_ffmpeg.get_ffmpeg_exe()
except Exception:
    FF = "ffmpeg"

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ZVPXD = os.path.join(ROOT, "tools", "zvpxd")

CLIPS = [
    # (name, lavfi source, size, frames, gop, extra encode args)
    ("tiny_key_176x144", "testsrc2=size=176x144:rate=10", "176x144", 10, 1, []),
    ("tiny_gop_176x144", "testsrc2=size=176x144:rate=10", "176x144", 20, 12, []),
    ("bars_key_320x240", "smptehdbars=size=320x240:rate=10", "320x240", 6, 1, []),
    ("bars_gop_320x240", "smptehdbars=size=320x240:rate=10", "320x240", 18, 10, []),
    ("mandel_gop_320x240", "mandelbrot=size=320x240:rate=10", "320x240", 16, 8, []),
    ("noise_qp40_320x240", "testsrc2=size=320x240:rate=10,noise=alls=22:allf=t",
     "320x240", 12, 8, ["-b:v", "64k"]),
    ("rgb_key_640x360", "rgbtestsrc=size=640x360:rate=10", "640x360", 5, 1, []),
    ("testsrc_gop_640x360", "testsrc2=size=640x360:rate=10", "640x360", 14, 7, []),
    ("bilinear_ver_320x240", "testsrc2=size=320x240:rate=10", "320x240", 10, 6,
     ["-cpu-used", "5", "-deadline", "realtime"]),
    ("qp10_176x144", "testsrc2=size=176x144:rate=10", "176x144", 8, 4,
     ["-b:v", "2M"]),
]


def run(cmd):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if r.returncode != 0:
        sys.stderr.write(r.stderr.decode()[-2000:])
        raise SystemExit("cmd failed: " + " ".join(cmd[:6]))


def main():
    outdir = os.path.join(tempfile.gettempdir(), "zvpx_golden")
    os.makedirs(outdir, exist_ok=True)
    fails = 0

    for name, src, size, frames, gop, extra in CLIPS:
        ivf = os.path.join(outdir, name + ".ivf")
        ref = os.path.join(outdir, name + ".ref.yuv")
        mine = os.path.join(outdir, name + ".mine.yuv")

        # 1. encode
        run([FF, "-y", "-hide_banner", "-loglevel", "error",
             "-f", "lavfi", "-i", src, "-frames:v", str(frames),
             "-c:v", "libvpx", "-b:v", "300k", "-g", str(gop),
             "-pix_fmt", "yuv420p"] + extra + [ivf])

        # 2. reference decode (libvpx decoder)
        run([FF, "-y", "-hide_banner", "-loglevel", "error",
             "-c:v", "libvpx", "-i", ivf,
             "-f", "rawvideo", "-pix_fmt", "yuv420p", ref])

        # 3. our decode
        run([ZVPXD, ivf, mine])

        # 4. compare
        a = open(ref, "rb").read()
        b = open(mine, "rb").read()
        if a == b:
            print(f"PASS {name} ({len(a)} bytes, {frames} frames)")
        else:
            fails += 1
            if len(a) != len(b):
                print(f"FAIL {name}: size ref={len(a)} mine={len(b)}")
            else:
                diffs = [i for i in range(len(a)) if a[i] != b[i]]
                print(f"FAIL {name}: {len(diffs)} differing bytes; "
                      f"first at {diffs[0] if diffs else -1}")
                i = diffs[0]
                print(f"     ref[{i}]={a[i]} mine[{i}]={b[i]}")

    print("ALL PASS" if fails == 0 else f"{fails} FAILURES")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
