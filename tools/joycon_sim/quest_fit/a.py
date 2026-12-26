import sys; sys.path[:0]=['..']
import read_quest as R, numpy as np
r=R.load('recording.txt'); t=r['t']; seen=r['seen']; P=r['pos']; Q=r['rot']
gap=np.diff(t); print('gaps >0.1 s:',[(round(float(t[i]),1),round(float(gap[i]),2)) for i in np.where(gap>.1)[0]][:20])
for i,n in enumerate(('head','left','right')): 
    u=seen[:,i]==0; e=np.where(np.diff(np.r_[0,u.astype(int),0]))[0].reshape(-1,2); print(n,'untracked %.1f%%'%(100*u.mean()),[(round(float(t[a]),1),round(float(t[b-1]-t[a]),1)) for a,b in e if t[b-1]-t[a]>.3][:12])
def fwd(q): w,x,y,z=q.T; return np.stack([-2*(x*z+w*y),-2*(y*z-w*x),-(1-2*(x*x+y*y))],1)
f=fwd(Q[:,0]); yaw=np.arctan2(-f[:,0],-f[:,2]); c,s=np.cos(yaw),np.sin(yaw)
def rel(h):  # from the head, turned so that ahead is -z: right, up, back
    d=P[:,h]-P[:,0]; return np.stack([d[:,0]*c-d[:,2]*s,d[:,1],d[:,0]*s+d[:,2]*c],1)
H=[rel(1),rel(2)]; ok=seen.all(1)
st=r['steps']+[('end',t[-1])]
print('step      head height | left hand median (right,up,back) lo..hi up | right ... | speeds typical/98%')
for (n,a),(_,b) in zip(st,st[1:]):
    m=(t>=a)&(t<b)&ok; 
    if m.sum()<30: print(n,'few frames',m.sum()); continue
    o='%-7s %5.1fs %.2f '%(n,b-a,np.median(P[m,0,1]))
    for h in (0,1):
        x=H[h][m]; v=np.linalg.norm(np.diff(H[h],axis=0),axis=1)*60; vm=v[m[1:]]; o+='| (%+.2f %+.2f %+.2f) up %+.2f..%+.2f back %+.2f..%+.2f spd %.1f/%.1f '%(*np.median(x,0),*np.percentile(x[:,1],[2,98]),*np.percentile(x[:,2],[2,98]),np.median(vm),np.percentile(vm,98))
    print(o)
