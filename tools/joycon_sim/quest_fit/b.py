import contextlib,io
with contextlib.redirect_stdout(io.StringIO()): exec(open('a.py').read())
V=[np.gradient(h,1/60,axis=0) for h in H]; W=[np.gradient(P[:,h+1],1/60,axis=0) for h in (0,1)]
j=np.linalg.norm(np.diff(P,axis=0),axis=2)*60; print('head speed max %.1f; frames with head over 3 m/s: %d; hand over 15 m/s: %d'%(j[ok[1:],0].max(),(j[ok[1:],0]>3).sum(),(j[ok[1:],1:]>15).any(1).sum()))
hh=np.histogram(np.concatenate([H[h][ok&(V[h][:,2]>1)&(abs(V[h][:,1])<.6*V[h][:,2]),1] for h in (0,1)]),bins=np.arange(-.9,.2,.05)); print('height below head while pulling back fast:',dict(zip(hh[1][:-1].round(2),hh[0])))
print('--- strokes: hand low and going back')
for h,n in ((0,'left'),(1,'right')):
    lo=ok&(H[h][:,1]<-.55)&(V[h][:,2]>.6); e=np.where(np.diff(np.r_[0,lo.astype(int),0]))[0].reshape(-1,2); S=[(a,b) for a,b in e if (b-a)>=4]
    z0=np.array([H[h][a,2] for a,b in S]); z1=np.array([H[h][b-1,2] for a,b in S]); y=np.array([H[h][a:b,1].min() for a,b in S]); d=np.array([(b-a)/60 for a,b in S]); vm=np.array([V[h][a:b,2].max() for a,b in S]); x=np.array([H[h][a:b,0].mean() for a,b in S])
    q=lambda v: np.percentile(v,[10,50,90]).round(2); print(n,len(S),'from',q(z0),'to',q(z1),'(+ = behind head) lowest',q(y),'seconds',q(d),'top speed',q(vm),'side',q(x))
Sh=[np.array([sx*.17,-.20,.05]) for sx in (-1,1)]
for h in (0,1): d=np.linalg.norm(H[h]-Sh[h],axis=1)[ok]; print('shoulder to hand (guess at the shoulder): 5,50,95,99.5%',np.percentile(d,[5,50,95,99.5]).round(2))
f1=[fwd(Q[:,h]) for h in (1,2)]
for h in (0,1):
    pit=np.degrees(np.arcsin(np.clip(f1[h][:,1],-1,1))); m=ok&(t<13); print('controller tilt up, resting: %.0f'%np.median(pit[m]),'all 5,50,95:',np.percentile(pit[ok],[5,50,95]).round())
