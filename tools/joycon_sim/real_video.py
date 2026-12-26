# Paths are relative to a scratch folder (see README).
# Real hands (rings) against the old and new arms (dots), on the same stretch of play.
import numpy as np, sys
from PIL import Image, ImageDraw, ImageFont
part,parts=int(sys.argv[1]),int(sys.argv[2]); J='../jt/'
new,old=[np.loadtxt(J+f'tr/playa-{s}-15.csv',delimiter=',') for s in (2,1)]; real=[np.loadtxt(J+f'sw/playa{h}.csv',delimiter=',') for h in (0,1)]
T0,DUR,FPS=17,16,30; N=DUR*FPS; S=2; W,H=1280*S,720*S
reg='/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf'
import os
if not os.path.exists(reg): reg='../mpl/matplotlib/mpl-data/fonts/ttf/DejaVuSans.ttf'
font=lambda s: ImageFont.truetype(reg,s*S); f16,f20,f30=font(16),font(20),font(30)
BG,ST,INK,MUT,COL,FUR,FL='#0E1116','#161D2A','#F2F4F8','#8C96A8',('#2EC4B6','#FF6B57'),'#5B4A42','#75625A'
at=lambda g,h,t: np.array([np.interp(t,g[:,0],g[:,4+3*h+i]) for i in range(3)])-[0,1.1,0]
rl=lambda h,t: np.array([np.interp(t,real[h][:,0],real[h][:,1+i]) for i in range(3)])
def frame(i):
    t=T0+i/FPS; im=Image.new('RGB',(W,H),BG); d=ImageDraw.Draw(im); d.text((24*S,18*S),'Your real hands (rings) and the arms made from turning alone (dots)',font=f20,fill=INK)
    for r,(g,name) in enumerate(((old,'Before: v0.14 arms'),(new,'Now: v0.15 "real" arms'))):
        for h in (0,1):
            x0,y0=24+h*620,60+r*312; w,hh=612,300; d.rectangle([x0*S,y0*S,(x0+w)*S,(y0+hh)*S],fill=ST); k=225; ox,oy=x0+w/2,y0+62
            pt=lambda p:((ox-p[2]*k)*S,(oy-p[1]*k)*S)            # from the side, front to the right
            gy=(oy+.77*k)*S; d.line([(x0*S+20*S,gy),((x0+w-20)*S,gy)],fill='#3A4660',width=S)
            d.ellipse([(ox-24)*S,(oy-24)*S,(ox+24)*S,(oy+24)*S],fill=FUR); sh=(0,-.22,.0); d.line([pt((0,-.1,0)),pt((0,-.62,.03))],fill=FUR,width=46*S)
            tr=[pt(rl(h,t-q/60)) for q in range(24,-1,-1)]; d.line(tr,fill='#4A5570',width=2*S)
            p=at(g,h,t); c=pt(p); d.line([pt(sh),c],fill=FL,width=12*S); d.ellipse([c[0]-11*S,c[1]-11*S,c[0]+11*S,c[1]+11*S],fill=COL[h])
            q=pt(rl(h,t)); d.ellipse([q[0]-17*S,q[1]-17*S,q[0]+17*S,q[1]+17*S],outline=INK,width=3*S)
            d.text(((x0+14)*S,(y0+10)*S),name+(', left' if h==0 else ', right'),font=f16,fill=INK); d.text(((x0+14)*S,(y0+hh-28)*S),'%.0f cm apart'%(100*np.linalg.norm(p-rl(h,t))),font=f16,fill=MUT); d.text(((x0+w-62)*S,(y0+hh-28)*S),'front',font=f16,fill=MUT)
    d.text((24*S,688*S),'Your recording played back through simulated Joy-Con sensors, seen from the side. Not the real game.',font=f16,fill=MUT)
    return im.resize((1280,720),Image.LANCZOS)
if parts==0: frame(part).save('still.png')
else:
    with open(f'part{part}.rgb','wb') as o:
        for i in range(N*part//parts,N*(part+1)//parts): o.write(frame(i).tobytes())
