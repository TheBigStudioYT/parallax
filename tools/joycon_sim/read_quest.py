# Reads a quest-recording-*.txt: read_quest.py file -> summary; or import and call load(file).
import base64, sys
import numpy as np
def load(name):
    lines = {l.split(' ', 1)[0]: l.split(' ', 1)[1].strip() for l in open(name, encoding='utf-8') if ' ' in l}
    b = np.frombuffer(base64.b64decode(lines['moves']), np.uint8).reshape(-1, 51)
    out = {'headset': lines['headset'], 'calibration': lines['calibration'], 't': b[:, :4].copy().view('<u4')[:, 0] / 1e6}
    p = b[:, 4:46].copy().view('<i2').reshape(-1, 3, 7).astype(float)
    out['pos'], out['rot'] = p[:, :, :3] / 10000, p[:, :, 3:] / 32767   # headset, left, right; metres; w x y z
    out['seen'] = (b[:, 46:47] >> np.arange(3)) & 1; out['squeeze'] = b[:, 47:51] / 255
    s = lines.get('steps_ms', '').split(); out['steps'] = [(s[i], int(s[i + 1]) / 1000) for i in range(0, len(s) - 1, 2)]
    q = np.frombuffer(base64.b64decode(lines.get('pads', '')), np.uint8)[8:].reshape(-1, 54)
    out['pad_t'], out['pad_side'], out['pads'] = q[:, :4].copy().view('<u4')[:, 0] / 1e6, q[:, 4], q[:, 5:]
    return out
if __name__ == '__main__':
    r = load(sys.argv[1]); t = r['t']
    print(r['headset'], '| %.1f s, %.1f a second, tracked %s%%' % (t[-1] - t[0], (len(t) - 1) / (t[-1] - t[0]), (100 * r['seen'].mean(0)).round()))
    print('steps', r['steps']); print('controller reports: %d' % len(r['pads']))
    ok = r['seen'].all(1); d = r['pos'][ok]
    for h, n in ((1, 'left'), (2, 'right')):
        v = d[:, h] - d[:, 0]; sp = np.linalg.norm(np.diff(r['pos'][:, h], axis=0), axis=1)[ok[1:]] / np.diff(t)[ok[1:]]
        print(n, 'hand from the head: median', np.median(v, 0).round(2), 'range', np.percentile(v, 2, 0).round(2), 'to', np.percentile(v, 98, 0).round(2), '| speed, typical %.1f, fastest 2%% %.1f m/s' % (np.median(sp), np.percentile(sp, 98)))
