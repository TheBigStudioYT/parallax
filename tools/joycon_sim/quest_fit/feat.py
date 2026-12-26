import sys; sys.path.insert(0,'.')
exec(open('b.py').read().split("print('--- strokes")[0].replace('print(','(lambda *a,**k:None)('))
def turnY(v): return np.stack([v[:,0]*c-v[:,2]*s,v[:,1],v[:,0]*s+v[:,2]*c],1)   # into "ahead = -z"
def axis(q,k):
    w,x,y,z=q.T
    return np.stack([[1-2*(y*y+z*z),2*(x*y+w*z),2*(x*z-w*y)],[2*(x*y-w*z),1-2*(x*x+z*z),2*(y*z+w*x)],[2*(x*z+w*y),2*(y*z-w*x),1-2*(x*x+y*y)]][k],1)
def smooth(v,n=3): k=np.ones(n)/n; return np.stack([np.convolve(v[:,i],k,'same') for i in range(3)],1)
def leaky(v,tau): o=np.zeros_like(v); a=np.exp(-1/60/tau); 
def leak(v,tau):
    o=np.zeros_like(v); a=np.exp(-1/60/tau)
    for i in range(1,len(v)): o[i]=o[i-1]*a+v[i]/60
    return o
X=[];Y=[];G=[];VV=[]
for h in (0,1):
    mir=np.array([-1.,1,1]) if h==0 else np.ones(3)
    fw=turnY(-axis(Q[:,h+1],2)); up=turnY(axis(Q[:,h+1],1)); rt=turnY(axis(Q[:,h+1],0))
    pos=H[h]*mir; F=fw*mir; U=up*mir                                    # mirrored so that both are right hands
    acc=turnY(smooth(np.gradient(np.gradient(smooth(P[:,h+1]),1/60,axis=0),1/60,axis=0)))*mir; acc=np.clip(acc,-80,80)
    v1=leak(acc,.25); v2=leak(acc,.6); p1=leak(v1,.25); p2=leak(v2,.6)
    dF=np.gradient(F,1/60,axis=0); 
    def lag(a,n): return np.r_[np.repeat(a[:1],n,0),a[:-n]] if n else a
    turn=[lag(k,n) for k in (F,U) for n in (0,3,6,12,20,30)]+[lag(k,n)/10 for k in (dF,) for n in (0,3,6)]
    imu=[v1,v2,p1*4,p2*2]+[lag(acc,n)/30 for n in (0,3,6)]
    X.append((np.concatenate(turn,1),np.concatenate(imu,1),F,U)); Y.append(pos); G.append(ok&(np.arange(len(t))>40)&(np.linalg.norm(pos,axis=1)<1.1)); VV.append(np.linalg.norm(np.gradient(pos,1/60,axis=0),axis=1))
blk=(np.arange(len(t))*8//len(t))
