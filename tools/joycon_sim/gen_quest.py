# Real play (play.csv from quest_fit/realfit.py) as the raw sensor reports a Joy-Con and a DualShock would
# have sent, with sensor errors. usage: gen_quest.py play.csv from seconds out_prefix [seed]
import sys, numpy as np
P=np.loadtxt(sys.argv[1],delimiter=','); a,T=float(sys.argv[2]),float(sys.argv[3]); out=sys.argv[4]; rng=np.random.default_rng(int(sys.argv[5]) if len(sys.argv)>5 else 1)
t0=P[:,0]; dt=.005; n=int(T/dt)//3*3; tt=a+np.arange(n)*dt; lead=int(3/dt)//3*3   # 3 s held at rest first, to recentre
def quat(R):
    q=np.empty((len(R),4)); q[:,0]=np.sqrt(np.maximum(0,1+R[:,0,0]+R[:,1,1]+R[:,2,2]))/2; q[:,1]=np.sqrt(np.maximum(0,1+R[:,0,0]-R[:,1,1]-R[:,2,2]))/2; q[:,2]=np.sqrt(np.maximum(0,1-R[:,0,0]+R[:,1,1]-R[:,2,2]))/2; q[:,3]=np.sqrt(np.maximum(0,1-R[:,0,0]-R[:,1,1]+R[:,2,2]))/2
    q[:,1]=np.copysign(q[:,1],R[:,2,1]-R[:,1,2]); q[:,2]=np.copysign(q[:,2],R[:,0,2]-R[:,2,0]); q[:,3]=np.copysign(q[:,3],R[:,1,0]-R[:,0,1])
    for i in range(1,len(q)):
        if q[i]@q[i-1]<0: q[i]*=-1
    return q
def smooth(v,k): w=np.hanning(k+2)[1:-1]; w/=w.sum(); pad=np.pad(v,((k//2,k//2),(0,0)),'edge'); return np.stack([np.convolve(pad[:,i],w,'valid') for i in range(v.shape[1])],1)
def qm(a,b): w,x,y,z=a.T; W,X,Y,Z=b.T; return np.stack([w*W-x*X-y*Y-z*Z,w*X+x*W+y*Z-z*Y,w*Y-x*Z+y*W+z*X,w*Z+x*Y-y*X+z*W],1)
def rot(q,v): return qm(qm(q,np.c_[np.zeros(len(v)),v]),q*[1,-1,-1,-1])[:,1:]
truth=[np.r_[np.arange(lead)*dt,lead*dt+tt-a]]
for side in (0,1):
    F=P[:,8+6*side:11+6*side]; U=P[:,11+6*side:14+6*side]; pos=P[:,2+3*side:5+3*side]; R=np.stack([np.cross(F,U),U,-F],2); q=quat(R)
    q=np.stack([np.interp(tt,t0,q[:,i]) for i in range(4)],1); p=np.stack([np.interp(tt,t0,pos[:,i]) for i in range(3)],1)
    e=np.linspace(0,1,lead)[:,None]; ease=np.clip((e-.75)/.25,0,1); ease=ease*ease*(3-2*ease); one=np.array([[1.,0,0,0]]); s=1 if q[0,0]>=0 else -1
    q=np.r_[one*(1-ease)+q[:1]*s*ease,q*s]; p=np.r_[np.repeat(p[:1],lead,0),p]
    q=smooth(q,9); q/=np.linalg.norm(q,axis=1)[:,None]; p=smooth(p,13); N=len(q); cj=q*[1,-1,-1,-1]
    A=np.gradient(np.gradient(p,dt,axis=0),dt,axis=0); acc=rot(cj,A/9.81+[0,1,0]); d=qm(cj[:-1],q[1:]); w=2*d[:,1:]*np.sign(d[:,:1])/dt; w=np.r_[w,w[-1:]]
    acc=acc*(1+rng.uniform(-.01,.01,3))+rng.normal(0,.015,3)+rng.normal(0,.006,(N,3)); gyr=np.degrees(w)*(1+rng.uniform(-.015,.015,3))+rng.uniform(-1,1,3)+rng.normal(0,.2,(N,3))
    press=np.arange(N)>lead; sx=-1 if side==0 else 1
    toS=lambda c:np.c_[-c[:,2],sx*c[:,0],-sx*c[:,1]]
    raw=np.c_[toS(acc)*2048,toS(gyr)/.070].round().clip(-32768,32767).astype('<i2'); J=np.zeros((N//3,49),np.uint8); J[:,0]=0x30; J[:,13:]=raw.reshape(N//3,18).view(np.uint8).reshape(N//3,36)
    J[:,3 if side else 5]=np.where(press[2::3],0x80,0); J[:,7]=J[:,10]=8; J[:,8]=J[:,11]=0x80; J.tofile(f'{out}{side}.bin')
    D=np.zeros((N,64),np.uint8); D[:,0]=1; D[:,1:5]=128; D[:,5]=8; D[:,6]=np.where(press,4 if side==0 else 8,0); D[:,30]=8
    D[:,10:12]=((np.arange(N)*937.5).astype(np.int64)%65536).astype('<u2').reshape(-1,1).view(np.uint8)
    D[:,13:19]=(gyr*16.384).round().clip(-32768,32767).astype('<i2').view(np.uint8).reshape(N,6); D[:,19:25]=(acc*8192).round().clip(-32768,32767).astype('<i2').view(np.uint8).reshape(N,6); D.tofile(f'{out}{side}.ds4')
    m=slice(2,None,3); np.savetxt(f'{out}{side}.csv',np.c_[truth[0][m],p[m],np.full(N//3,-1),q[m]],fmt='%.5f',delimiter=',')
