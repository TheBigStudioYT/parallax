# Reads a CamTrackAR .hfcs: time (s), position (m), rotation (degrees, as stored).
import sys, xml.etree.ElementTree as ET
import numpy as np
def load(name):
    r = ET.parse(name).getroot(); cam = next(r.iter('CameraLayer')); av = next(r.iter('AudioVideoSettings'))
    def keys(tag, leaf):
        for p in cam.iter(tag):
            a = p.find('Animation')
            if a is not None: return [(float(k.get('Time')), [float(next(k.iter(leaf)).get(c)) for c in 'XYZ']) for k in a]
    p, o = keys('position', 'FXPoint3_32f'), keys('orientation', 'Orientation3D')
    return float(av.find('FrameRate').text), np.array([k[0] for k in p]), np.array([k[1] for k in p]) * 2.8352 / 1000, np.array([k[1] for k in o])
if __name__ == '__main__':
    fps, t, p, o = load(sys.argv[1]); print('fps', fps, 'frames', len(t), 'times', t[:4], t[-1]); print('pos range', p.min(0).round(3), p.max(0).round(3)); print('rot range', o.min(0).round(1), o.max(0).round(1)); print(p[:3], o[:3])
