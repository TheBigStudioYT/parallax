# Learns where a hand is (from the head: right, up, back) from how its controller is turned.
exec(open('feat.py').read())
import warnings; warnings.filterwarnings('ignore')
def rotY(v,a): c_,s_=np.cos(a),np.sin(a); return np.stack([v[:,0]*c_+v[:,2]*s_,v[:,1],-v[:,0]*s_+v[:,2]*c_],1)
def ang(F,U):  # heading (+right), tip (+down), roll about where it points; heading from the top when tipped past down
    Rt=np.cross(F,U); flat=np.hypot(F[:,0],F[:,2]); hd=np.where((U[:,1]>0)&(flat>.5),np.arctan2(F[:,0],-F[:,2]),np.nan)
    for i in range(1,len(hd)):
        if np.isnan(hd[i]): hd[i]=hd[i-1]
    hd=np.nan_to_num(hd); ah=F[:,0]*np.sin(hd)-F[:,2]*np.cos(hd); return hd,np.arctan2(-F[:,1],ah)
def mats(h): F,U=X[h][2],X[h][3]; return np.stack([np.cross(F,U),U,-F],2)   # columns: right, up, back (mirrored for the left)
def mean(R): u,_,v=np.linalg.svd(R.sum(0)); return u@np.diag([1,1,np.linalg.det(u@v)])@v
Fz=[];Uz=[];REST=[]
for h in (0,1):
    R=mats(h); m=G[h]&(t>9)&(t<13)&(VV[h]<.4)
    if m.sum()<30: m=G[h]&(t<13)
    r0=mean(R[m]); REST.append(r0); N=R@r0.T                     # turned from rest: rest = level, pointing ahead
    Fz.append(-N[:,:,2]); Uz.append(N[:,:,1])
    hd,tp=ang(Fz[h],Uz[h]); lv=G[h]&(abs(tp)<np.radians(40)); av=np.median(hd[lv]); Fz[h]=rotY(Fz[h],av); Uz[h]=rotY(Uz[h],av); print('pointing on average %.0f deg out, taken off'%np.degrees(av))   # as the app's auto-centring does
    print('hand',h,'rest from',m.sum(),'frames at',np.median(Y[h][m],0).round(2),'| tilt from rest: 2,50,98%%: %s | heading %s'%(np.degrees(np.percentile(tp[G[h]],[2,50,98])).round(),np.degrees(np.percentile(hd[G[h]],[10,50,90])).round()))
def feats(F,U):
    R=np.cross(F,U); B=np.c_[F,U,R]; i,j=np.triu_indices(9); return np.c_[np.ones(len(B)),B,B[:,i]*B[:,j]]
g=np.r_[G[0],G[1]]; FF=np.r_[Fz[0],Fz[1]][g]; UU=np.r_[Uz[0],Uz[1]][g]; y=np.r_[Y[0],Y[1]][g]; b=np.r_[blk,blk][g]; sp=np.r_[VV[0],VV[1]][g]; low=(y[:,1]<-.55)&(sp>1)
rng=np.random.default_rng(0)
def held(F,U,n,sh=(8,9,18)):  # the same moments, held differently in the hand: heading, tilt, roll (degrees)
    hd,tp,rl=[rng.normal(0,np.radians(k),n) for k in sh]; seg=np.repeat(np.arange(n//120+1),120)[:n]; hd,tp,rl=hd[seg],tp[seg],rl[seg]
    R=np.cross(F,U); F1=F*np.cos(tp)[:,None]+U*np.sin(tp)[:,None]; U1=np.cross(R,F1); U2=U1*np.cos(rl)[:,None]+R*np.sin(rl)[:,None]
    c_,s_=np.cos(hd)[:,None],np.sin(hd)[:,None]; ro=lambda v: np.c_[v[:,:1]*c_+v[:,2:]*s_,v[:,1:2],-v[:,:1]*s_+v[:,2:]*c_]; return ro(F1),ro(U2)
def train(m,lam=30,k=3):
    A=[feats(FF[m],UU[m])]; B=[y[m]]; w=[np.ones(m.sum())]
    for _ in range(k): a=held(FF[m],UU[m],m.sum()); A.append(feats(*a)); B.append(y[m]); w.append(np.ones(m.sum())*.7)
    A=np.concatenate(A); B=np.concatenate(B); W=np.concatenate(w)*np.tile(1+1.5*low[m],k+1); L=np.eye(A.shape[1])*lam; L[0,0]=1e-6
    return np.linalg.solve(A.T@(A*W[:,None])+L,A.T@(B*W[:,None]))
if __name__=='__main__':
    for lam in (3,30,300):
        p=np.zeros_like(y); q=np.zeros_like(y); H_=held(FF,UU,len(y))
        for k in range(8): c0=train(b!=k,lam); p[b==k]=feats(FF[b==k],UU[b==k])@c0; q[b==k]=feats(H_[0][b==k],H_[1][b==k])@c0
        e=np.linalg.norm(p-y,axis=1); e2=np.linalg.norm(q-y,axis=1); print('lam %g: typical miss %.1f cm, in pushes %.1f | held differently %.1f, in pushes %.1f | height in pushes: real %.2f, learned %.2f'%(lam,100*np.median(e),100*np.median(e[low]),100*np.median(e2),100*np.median(e2[low]),np.median(y[low,1]),np.median(p[low,1])))
    half=lambda i: np.r_[G[0],G[1]]
    C=train(np.ones(len(y),bool),30); np.save('C.npy',C)
    out=open('../../../host/src/realarm_data.h','w')
    out.write("// Made by tools/joycon_sim/quest_fit.py from a recording of real play with a headset: where a\n// right hand is, from the head (metres: right, up, back), as a curve of how its controller is\n// turned from its resting pose. One row each: 1, the nine numbers forward, up, right (x y z), then\n// every product of two of them.\n#pragma once\n\nconstexpr float kRealArm[55][3] = {\n")
    for r_ in C: out.write('    {%.5ff, %.5ff, %.5ff},\n'%tuple(r_))
    out.write('};\n'); out.close()
    # For replay_test: the turning as the app sees it (left hand mirrored back), and halves learnt from the other half.
    al=np.arange(len(t)); cols=[t,ok.astype(int),H[0],H[1]]
    for h in (0,1): mi=np.array([-1.,1,1]) if h==0 else np.ones(3); cols+=[Fz[h]*mi,Uz[h]*mi]
    np.savetxt('play.csv',np.column_stack(cols),fmt='%.4f',delimiter=',')
    hf=np.r_[np.arange(len(t)),np.arange(len(t))][g]<len(t)//2; Ch=[train(~hf,30),train(hf,30)]
    pl=[]
    for h in (0,1): A_=feats(Fz[h],Uz[h]); q=np.where((al<len(t)//2)[:,None],A_@Ch[0],A_@Ch[1]); pl.append(q*(np.array([-1.,1,1]) if h==0 else 1))
    np.savetxt('held.csv',np.column_stack(pl),fmt='%.4f',delimiter=',')
