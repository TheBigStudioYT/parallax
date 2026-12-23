# Joy-Con sessions where the arm MOVES and the wrist TURNS separately -> 0x30 reports + truth.
# usage: gen_swing.py strokes|single|slow|twist|still|turn|climb|punch|slam side seconds out.bin truth.csv [seed]
import numpy as np, sys
kind=sys.argv[1]; side=int(sys.argv[2]); T=float(sys.argv[3]); out,tout=sys.argv[4:6]
rng=np.random.default_rng(int(sys.argv[6]) if len(sys.argv)>6 else 1)
dt=.005; N=int(T/dt)//3*3; t=np.arange(N)*dt; g=9.81; rad=np.radians
def ease(u): u=np.clip(u,0,1); return u**3*(10-15*u+6*u*u)        # a natural reach
P=np.zeros((N,3)); press=np.zeros(N,bool); stroke=np.full(N,-1); pitch=np.zeros(N)
if kind in('strokes','single','slow'):
    # push back on the ground, lift and reach forward; pushes aim up to 25 deg left / right
    push,back,pause={'strokes':(.25,.35,0),'single':(.3,.4,.5),'slow':(.8,.8,.3)}[kind]
    x=np.zeros(3); s=1.5; k=0
    P[:]=0
    def seg(s0,d,disp,lift,dp):
        global pitch
        u=ease((t-s0)/d); m=(t>=s0)&(t<s0+d)
        P[:]+=u[:,None]*disp; P[:,1]+=np.where(m,lift*np.sin(np.pi*np.clip((t-s0)/d,0,1))**2,0); pitch+=u*dp
    seg(s,.4,np.array([0,0,-.3]),.1,rad(-15)); s+=.4+pause
    while s+push+back+pause*2<T-1:
        a=rad(rng.uniform(-25,25)); D=rng.uniform(.35,.55); d=np.array([np.sin(a)*D,-.03,np.cos(a)*D]); tw=rad(rng.uniform(20,45))
        seg(s,push,d,0,tw); m=(t>=s)&(t<s+push); press|=m; stroke[m]=k; s+=push+pause
        seg(s,back,-d,.15,-tw); s+=back+pause; k+=1
yaw=sum(rad(rng.uniform(3,8))*np.sin(2*np.pi*rng.uniform(.1,.6)*t+rng.uniform(0,6)) for _ in range(3)); yaw-=yaw[0]
roll=sum(rad(rng.uniform(3,8))*np.sin(2*np.pi*rng.uniform(.1,.6)*t+rng.uniform(0,6)) for _ in range(3))
env=ease((t-1)/.5)
if kind=='twist': pitch=pitch+env*rad(50)*np.sin(2*np.pi*1.2*t); yaw=yaw+env*rad(35)*np.sin(2*np.pi*.9*t); roll=roll+env*rad(40)*np.sin(2*np.pi*1.5*t)
if kind=='turn':   # turning arms: tip down and back by turns, triggers held; the hand itself wobbles about
    pitch=pitch+env*rad(10-(30-40*np.cos(2*np.pi*1.3*(t-1)+np.pi*side))); press|=t>1.5; stroke[press]=0
    P[:,0]+=env*.04*np.sin(2*np.pi*.7*t); P[:,1]+=env*.06*np.sin(2*np.pi*1.3*t+1); P[:,2]+=env*.08*np.sin(2*np.pi*1.3*t)
if kind=='climb':   # pointing up, pulling down by turns
    pitch=pitch+rad(10)+env*rad(25+35*np.cos(2*np.pi*.8*(t-1)+np.pi*side)); press|=t>2
    P[:,1]+=env*.10*np.cos(2*np.pi*.8*(t-1)+np.pi*side); P[:,2]+=env*.04*np.sin(2*np.pi*.8*t)
if kind in('punch','slam'):
    ev,first,go,back=(1.0,2+.5*side,.14,.30) if kind=='punch' else (2.5,2.5,.16,.60)
    pitch=pitch+env*rad(28 if kind=='punch' else 5); press|=(kind=='slam')&(t>1.5)
    for s0 in np.arange(first,T-1,ev):
        amp=rng.uniform(.18,.28) if kind=='punch' else rng.uniform(.25,.38)
        u=(ease((t-s0)/go)-ease((t-s0-go-.03)/back))*amp
        P[:,2]-=u*(np.cos(rad(18)) if kind=='punch' else 0); P[:,1]+=u*(np.sin(rad(18)) if kind=='punch' else -1)
        pitch-=u*rad(60 if kind=='slam' else 25)
if kind=='still': yaw*=.15; roll*=.15
yaw=yaw*env; roll=roll*env; pitch=pitch+rad(-10)
for j in range(5):   # tremor: turning, and about 0.02 g of shaking
    f=rng.uniform(4,10); pitch=pitch+rad(.12)*np.sin(2*np.pi*f*t+j); yaw=yaw+rad(.1)*np.sin(2*np.pi*(f+.7)*t+j)
    P+=0.00006*np.sin(2*np.pi*f*t[:,None]+rng.uniform(0,6,3))
def qm(a,b):
    w,x,y,z=a.T; W,X,Y,Z=b.T
    return np.stack([w*W-x*X-y*Y-z*Z,w*X+x*W+y*Z-z*Y,w*Y-x*Z+y*W+z*X,w*Z+x*Y-y*X+z*W],1)
def ax(a,i): q=np.zeros((N,4)); q[:,0]=np.cos(a/2); q[:,i]=np.sin(a/2); return q
Q=qm(qm(ax(yaw,2),ax(pitch,1)),ax(roll,3)); cj=Q*[1,-1,-1,-1]
def rot(q,v): return qm(qm(q,np.c_[np.zeros(N),v]),q*[1,-1,-1,-1])[:,1:]
S=P+rot(Q,np.tile([0,0,-.05],(N,1)))                 # the sensor sits 5 cm from the wrist
A=np.gradient(np.gradient(S,dt,axis=0),dt,axis=0)
dq=qm(cj[:-1],Q[1:]); w=2*dq[:,1:]*np.sign(dq[:,:1])/dt; w=np.r_[w,w[-1:]]
acc=rot(cj,A/g+[0,1,0]); acc=acc*(1+rng.uniform(-.01,.01,3))+rng.normal(0,.015,3)+rng.normal(0,.006,(N,3))
gyr=np.degrees(w)*(1+rng.uniform(-.015,.015,3))+rng.uniform(-1.5,1.5,3)+rng.normal(0,.2,(N,3))
toS=(lambda c:np.c_[-c[:,2],-c[:,0],c[:,1]]) if side==0 else (lambda c:np.c_[-c[:,2],c[:,0],-c[:,1]])
raw=np.c_[toS(acc)*2048,toS(gyr)/.070].round().clip(-32768,32767).astype('<i2')
R=np.zeros((N//3,49),np.uint8); R[:,0]=0x30; R[:,13:]=raw.reshape(N//3,18).view(np.uint8).reshape(N//3,36)
R[:,3 if side else 5]=np.where(press[2::3],0x80,0); R[:,7]=R[:,10]=8; R[:,8]=R[:,11]=0x80
R.tofile(out)
if len(sys.argv)>7:   # also as PS4 (USB) reports, one every 5 ms
    D=np.zeros((N,64),np.uint8); D[:,0]=1; D[:,1:5]=128; D[:,5]=8; D[:,6]=np.where(press,4 if side==0 else 8,0); D[:,30]=8
    D[:,10:12]=((np.arange(N)*937.5).astype(np.int64)%65536).astype('<u2').reshape(-1,1).view(np.uint8)
    D[:,13:19]=(gyr*16.384).round().clip(-32768,32767).astype('<i2').view(np.uint8).reshape(N,6)
    D[:,19:25]=(acc*8192).round().clip(-32768,32767).astype('<i2').view(np.uint8).reshape(N,6); D.tofile(sys.argv[7])
e=slice(2,None,3)
np.savetxt(tout,np.c_[t[e],S[e],stroke[e],Q[e]],fmt='%.5f',delimiter=',')
print(f'{kind}: {stroke.max()+1} strokes, peak {np.abs(A).max()/g:.1f} g, turning up to {np.degrees(np.abs(w)).max():.0f} deg/s')
