import numpy as np, sys
d=np.loadtxt(sys.argv[1],delimiter=',')
t=d[:,0]
for h,name in ((0,'left'),(1,'right')):
    c=1+h*12; vp=d[:,c:c+3]; vf=d[:,c+3:c+6]; tp=d[:,c+6:c+9]; tf=d[:,c+9:c+12]
    ang=np.degrees(np.arccos(np.clip((vf*tf).sum(1),-1,1))); pe=np.linalg.norm(vp-tp,axis=1)*100
    m=t>3
    hv=np.degrees(np.arctan2(-vf[:,0],-vf[:,2])); ht=np.degrees(np.arctan2(-tf[:,0],-tf[:,2])); he=(hv-ht+180)%360-180
    print(f"{name}: direction error mean {ang[m].mean():.1f} deg, 95% under {np.percentile(ang[m],95):.1f}, worst {ang[m].max():.1f}; hand position error mean {pe[m].mean():.1f} cm, worst {pe[m].max():.1f} cm; heading error at 30 s {he[np.searchsorted(t,30)]:+.1f}, 60 s {he[-1]:+.1f}")
    for lab,v,tr in (("turn",hv,ht),("tilt",np.degrees(np.arcsin(np.clip(vf[:,1],-1,1))),np.degrees(np.arcsin(np.clip(tf[:,1],-1,1))))):
        k=np.arange(0,len(t)-10,10); dv=v[k+10]-v[k]; dtr=tr[k+10]-tr[k]
        dv=(dv+180)%360-180; dtr=(dtr+180)%360-180; ok=np.abs(dtr)>3
        print(f"   {lab}: VR moves the same way as the Joy-Con in {100*np.mean(np.sign(dv[ok])==np.sign(dtr[ok])):.1f}% of {ok.sum()} moves over 3 degrees")
