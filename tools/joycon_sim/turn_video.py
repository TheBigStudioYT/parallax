# Paths are relative to a scratch folder holding ../jt/tr/gt_turn.csv and ../jt/sw/turn{0,1}.csv (see README).
# Draws the simulated run (cam_test's trace + the pretend Joy-Cons' real turning) as a video.
import numpy as np, sys, glob
from PIL import Image, ImageDraw, ImageFont
part,parts=int(sys.argv[1]),int(sys.argv[2]); J='../jt/'
g=np.loadtxt(J+'tr/gt_turn.csv',delimiter=','); q=[np.loadtxt(J+f'sw/turn{h}.csv',delimiter=',') for h in (0,1)]
T0,DUR,FPS=1.05,16,30; N=DUR*FPS; S=2; W,H=1280*S,720*S; ground=.2
F=[p for p in glob.glob('/usr/share/fonts/**/DejaVuSans*.ttf',recursive=True)] or glob.glob('../mpl/matplotlib/mpl-data/fonts/ttf/DejaVuSans.ttf')
reg=[p for p in F if p.endswith('DejaVuSans.ttf')][0]; font=lambda s: ImageFont.truetype(reg,s*S)
f16,f20,f30=font(16),font(20),font(30)
BG,ST,INK,MUT,TEAL,COR,YEL,FUR,FL,FACE='#0E1116','#161D2A','#F2F4F8','#8C96A8','#2EC4B6','#FF6B57','#F4B942','#5B4A42','#75625A','#B79A88'
cy,sy,cp,sp=np.cos(.62),np.sin(.62),np.cos(.38),np.sin(.38); V=(460,76,1256,640)
zoom=min(V[2]-V[0],V[3]-V[1])*1.55*S; mx,my=(V[0]+V[2])/2*S,(V[1]+(V[3]-V[1])*.48)*S
def proj(p):
    x,y,z=p[0],p[1]-.5,p[2]; x1=x*cy-z*sy; z1=-x*sy-z*cy; y2=y*cp+z1*sp; d=3.4-y*sp+z1*cp
    return None if d<.4 else (mx+zoom*x1/d,my-zoom*y2/d,d)
def trace(t): return np.array([np.interp(t,g[:,0],g[:,k]) for k in range(1,10)])
def tip(h,t):
    i=min(len(q[h])-1,np.searchsorted(q[h][:,0],t)); w,x,y,z=q[h][i,5:9]   # forward = R*(0,0,-1)
    fy=-2*(y*z-w*x); fz=-(1-2*(x*x+y*y)); return np.arctan2(-fy,-fz)
def frame(i):
    t=T0+i/FPS; b=trace(t); body=b[:3]; hand=[b[3:6],b[6:9]]
    im=Image.new('RGB',(W,H),BG); d=ImageDraw.Draw(im)
    def cap(a,c,w,col):
        a,c=[tuple(map(float,v[:2])) for v in (a,c)]; d.line([a,c],fill=col,width=max(1,int(w))); r=w/2
        for p in (a,c): d.ellipse([p[0]-r,p[1]-r,p[0]+r,p[1]+r],fill=col)
    d.rectangle([v*S for v in V],fill=ST)
    def line(a,c,w,col,near=False):
        a,c=proj(a),proj(c)
        if a and c: cap(a,c,w*zoom*2/(a[2]+c[2]),col)
    def ball(p,r,col,sq=1):
        p=proj(p)
        if p: r=r*zoom/p[2]; d.ellipse([p[0]-r,p[1]-r*sq,p[0]+r,p[1]+r*sq],fill=col)
    gx,gz=body[0]%.5,body[2]%.5
    for k in range(-14,15):
        for a,c in (((k*.5-gx,-body[1],-7),(k*.5-gx,-body[1],1.4)),((-7,-body[1],k*.5-gz),(7,-body[1],k*.5-gz)) if k<=2 else (None,None)):
            if a is None: continue
            a,c=proj(a),proj(c)
            if a and c: d.line([a[:2],c[:2]],fill='#2B3549',width=S)
    for far in range(4,-1,-1):
        for s in (-1,1):
            z=(np.floor(body[2]/3)-far)*3-body[2]
            if z<.9: line((s*1.3,0,z),(s*1.3,.7,z),.05,YEL); ball((s*1.3,.78,z),.07,YEL)
    ball((0,0,.02),.24,'#0D121B',.4); at=[(h[0],h[1]-ground,h[2]) for h in hand]
    for a in at: ball((a[0],0,a[2]),.07,'#0B1018',.4)
    def arm(h):
        s=np.array([(-.19,.19)[h],.68,0]); a=np.array(at[h]); D=a-s; L=max(.01,np.linalg.norm(D)); bone=max(.44,L*.505); o=np.array([(-.5,.5)[h],-.35,.8]); o=o-D*(o@D)/(L*L); e=s+D/2+o/np.linalg.norm(o)*np.sqrt(max(0,bone**2-L*L/4))
        line(s,e,.13,FL); line(e,a,.11,FL); down=at[h][1]<0.01
        if down: ball(a,.12,('#1F6F70','#8A4742')[h])
        ball(a,.075,(TEAL,COR)[h])
    front=[a[2]<-.12 for a in at]; arm(0)
    if front[1]: arm(1)
    for p,r,c in (((0,.36,.04),.17,FUR),((0,.48,.02),.19,FUR),((0,.62,0),.21,FUR),((0,.86,-.15),.09,FACE),((0,.88,-.03),.14,FUR),((0,.97,.01),.09,FUR),((-.14,.88,-.03),.035,FACE),((.14,.88,-.03),.035,FACE)): ball(p,r,c)
    if not front[0]: arm(0)
    if not front[1]: arm(1)
    d.rectangle([0,0,W,V[1]*S-1],fill=BG); d.rectangle([0,V[3]*S+1,W,H],fill=BG); d.rectangle([0,0,V[0]*S-1,H],fill=BG); d.rectangle([V[2]*S+1,0,W,H],fill=BG)
    d.text((24*S,20*S),'Turning arms: two virtual Joy-Cons',font=f30,fill=INK)
    for h in (0,1):                                   # the Joy-Con, from the side
        y0=76+h*288; d.rectangle([24*S,y0*S,440*S,(y0+276)*S],fill=ST)
        a=tip(h,t); c=np.array([232*S,(y0+140)*S]); u=np.array([np.cos(a),np.sin(a)])*82*S
        d.line([(60*S,c[1]),(404*S,c[1])],fill='#3A4660',width=S)
        cap(c-u,c+u,50*S,(TEAL,COR)[h]); n=np.array([u[1],-u[0]])/82; k=c+u*.45+n*.30*82*.55; d.ellipse([k[0]-10*S,k[1]-10*S,k[0]+10*S,k[1]+10*S],fill='#10151E')
        d.text((40*S,(y0+12)*S),('Left Joy-Con','Right Joy-Con')[h]+' (top end to the right)',font=f16,fill=INK)
        ang=np.degrees(a); d.text((40*S,(y0+246)*S),('tipped down %.0f°' if ang>=0 else 'tipped up %.0f°')%abs(ang),font=f16,fill=MUT)
        d.text((290*S,(y0+246)*S),'on the ground' if at[h][1]<.01 else 'in the air',font=f16,fill=(TEAL,COR)[h] if at[h][1]<.01 else MUT)
    d.text((480*S,92*S),'%.1f m   %.1f m/s'%(np.hypot(body[0],body[2]),np.hypot(*(trace(t+.25)[[0,2]]-trace(max(T0,t-.25))[[0,2]]))/(.5 if t-.25>T0 else t+.25-T0)),font=f20,fill=INK)
    d.text((24*S,668*S),"Simulation in a copy of Gorilla Tag's movement rules, not the real game. Only the turning of the controllers moves the hands.",font=f16,fill=MUT)
    return im.resize((1280,720),Image.LANCZOS)
if __name__=='__main__':
    if parts==0: frame(part).save('still.png')
    else:
        with open(f'part{part}.rgb','wb') as o:
            for i in range(N*part//parts,N*(part+1)//parts): o.write(frame(i).tobytes())
