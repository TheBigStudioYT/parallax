# Webcam video of two moving fists (from one photo, mirrored for the left hand), each partly
# hidden by a controller, blurred when fast -> raw 640x480 RGB frames + truth.
# usage: gen_fists.py fist.png out.rgb truth.csv [frames] [seed] [hide: 0/1] [thumb|dim|plain]
import sys, numpy as np
from PIL import Image, ImageDraw, ImageFilter
src, out, tout = sys.argv[1:4]; N = int(sys.argv[4]) if len(sys.argv) > 4 else 240
rng = np.random.default_rng(int(sys.argv[5]) if len(sys.argv) > 5 else 1); hide = len(sys.argv) > 6 and sys.argv[6] == '1'
W, H = 640, 480
fist = Image.open(src).convert('RGB')
look = sys.argv[7] if len(sys.argv) > 7 else 'plain'       # thumb: the controller hides the thumb
mask = Image.new('L', fist.size, 0); d = ImageDraw.Draw(mask)
d.rounded_rectangle((98, 62, 274, 240), 50, fill=255); d.rectangle((128, 200, 236, 354), fill=255)
mask = mask.filter(ImageFilter.GaussianBlur(6))
box = (190, 60, 272, 165) if look == 'thumb' else (165, 40, 205, 175)
ImageDraw.Draw(fist).rounded_rectangle(box, 14, fill=(45, 45, 50))      # the Joy-Con it holds
ImageDraw.Draw(mask).rounded_rectangle(box, 14, fill=255)
wall = Image.open(src).convert('RGB').crop((0, 0, 100, 100)).resize((W, H)).filter(ImageFilter.GaussianBlur(3))
tr = []
with open(out, 'wb') as f:
    ph = rng.uniform(0, 6); fr = 1.3
    for i in range(N):
        t = i / 30; pic = wall.copy(); row = [i]
        for h in (0, 1):                                      # 0 = left hand: right side of the picture
            a = 2 * np.pi * fr * t + ph + h * np.pi
            x = (440 if h == 0 else 200) + 25 * np.sin(a * .5 + h) + 45 * np.sin(2 * np.pi * .23 * t) ; y = 250 + 85 * np.sin(a)
            vy = 85 * 2 * np.pi * fr / 30 * np.cos(a)
            s = .55 + .08 * np.cos(a); rot = 25 * np.sin(a * .7 + h)
            im, m = fist, mask
            if h == 0: im, m = im.transpose(0), m.transpose(0)
            sz = (int(im.width * s), int(im.height * s))
            im = im.resize(sz).rotate(rot, expand=True); m = m.resize(sz).rotate(rot, expand=True)
            k = max(1, int(abs(vy) * .5))                      # half a frame of motion blur
            blur = lambda q: Image.fromarray(np.mean([np.roll(np.asarray(q, float), j - k // 2, 0) for j in range(k)], 0).astype(np.uint8))
            gone = hide and h == int(t / 2) % 2 and (t % 2) > 1.5   # now and then a hand drops out of view
            if not gone: pic.paste(blur(im), (int(x - im.width / 2), int(y - im.height / 2)), blur(m))
            row += [x, y, int(gone)]
        a = np.asarray(pic, float) + rng.normal(0, 4, (H, W, 3))
        if look == 'dim': a = a * .3 + rng.normal(0, 8, (H, W, 3))
        f.write(a.clip(0, 255).astype(np.uint8).tobytes()); tr.append(row)
        if i == 40: pic.save(out + '.png')
np.savetxt(tout, tr, fmt='%.1f', delimiter=',')
