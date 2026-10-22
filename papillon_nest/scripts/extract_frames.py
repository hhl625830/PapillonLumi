#!/usr/bin/env python3
import os
import imageio.v2 as imageio
from PIL import Image

VIDEOS = [
    "/Users/huhonglin/Downloads/IMG_3598.MOV",
    "/Users/huhonglin/Downloads/IMG_3599.MOV",
    "/Users/huhonglin/Downloads/IMG_3600.MOV",
    "/Users/huhonglin/Downloads/IMG_3601.MOV",
    "/Users/huhonglin/Downloads/IMG_3602.MOV",
    "/Users/huhonglin/Downloads/IMG_3603.MOV",
    "/Users/huhonglin/Downloads/IMG_3604.MOV",
]

OUT = "/tmp/jieqi_frames"
os.makedirs(OUT, exist_ok=True)
N_PER = 6

for v in VIDEOS:
    base = os.path.splitext(os.path.basename(v))[0]
    try:
        # pass 1: count frames
        r1 = imageio.get_reader(v, mode="I")
        total = 0
        for _ in r1:
            total += 1
        r1.close()
        print(f"== {base} total_frames={total}")

        if total == 0:
            continue
        step = max(1, total // N_PER)
        want = set(min(total - 1, i * step) for i in range(N_PER))

        # pass 2: save
        r2 = imageio.get_reader(v, mode="I")
        saved = 0
        for count, frame in enumerate(r2):
            if count in want:
                img = Image.fromarray(frame)
                w, h = img.size
                scale = min(1.0, 720.0 / max(w, h))
                if scale < 1.0:
                    img = img.resize((int(w * scale), int(h * scale)))
                outp = os.path.join(OUT, f"{base}_f{count:05d}.jpg")
                img.save(outp, quality=82)
                saved += 1
            if count >= total - 1:
                break
        r2.close()
        print(f"   saved {saved} frames -> {OUT}")
    except Exception as e:
        print(f"!! {base} failed: {e}")
