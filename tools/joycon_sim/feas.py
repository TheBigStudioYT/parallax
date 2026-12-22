# Can a Joy-Con's own accelerometer measure one fast stroke? 200 Hz, tilt error, bias, noise, clipping.
import numpy as np
rng=np.random.default_rng(1); fs=200; dt=1/fs; g=9.81
def trial(T,D,tilt,clip):
    n=int(round(T*fs)); m=int(.15*fs); N=n+2*m
    t=np.arange(n)/n; prof=(1-np.cos(2*np.pi*t))        # start and end at rest
    v=np.zeros(N); v[m:m+n]=prof*D/T
    a=np.gradient(v,dt); th=np.radians(tilt)*rng.choice([-1,1])
    bias=rng.normal(0,.01*g)
    meas=np.clip(a*np.cos(th)+rng.normal(0,.02*g,N),-clip*g,clip*g)+g*np.sin(th)+bias
    raw=meas.copy(); vi=np.cumsum(raw)*dt; x_raw=vi.sum()*dt
    base=np.r_[raw[:m//2],raw[-m//2:]].mean()       # leftover while momentarily still
    vz=np.cumsum(raw-base)*dt; vz-=np.linspace(0,vz[-1],N); x_z=vz.sum()*dt
    live=(np.cumsum(raw-raw[:m//2].mean())*dt)                   # live: only knows the start
    return abs(x_raw-D)/D,abs(x_z-D)/D,abs(live[:m+n].sum()*dt-D)/D
print("stroke        peak g   tilt  naive  live(start-still)  after-the-fact   (median error, % of stroke)")
for T,D in((.2,.5),(.3,.5),(.5,.5),(1.0,.5)):
  for tilt in(2,5):
    r=np.array([trial(T,D,tilt,16) for _ in range(400)]); pk=2*np.pi*D/T**2/g
    print(f"{D} m in {T:.1f}s  {pk:5.1f}   {tilt} deg {np.median(r[:,0])*100:5.0f}% {np.median(r[:,2])*100:10.0f}% {np.median(r[:,1])*100:16.0f}%   clipped at 8 g: {np.median([trial(T,D,tilt,8)[2] for _ in range(200)])*100:.0f}%")
# no still moment: 10 s of non-stop strokes
for tilt in(2,5):
    N=10*fs; t=np.arange(N)*dt; x=.25*np.sin(2*np.pi*2*t); a=np.gradient(np.gradient(x,dt),dt)
    meas=a+g*np.sin(np.radians(tilt))*np.sin(2*np.pi*.3*t)+rng.normal(0,.02*g,N)
    v=p=0; hp=[]; 
    for k in range(N):
        v+=(meas[k]-4*v)*dt; p+=(v-4*p)*dt; hp.append(p)
    hp=np.array(hp)[N//5:]; tx=x[N//5:]; best=max((np.corrcoef(hp[l:],tx[:len(tx)-l])[0,1] if l>0 else np.corrcoef(hp[:l or None],tx[-l:])[0,1],l) for l in range(-40,41))
    print(f"non-stop 2 Hz strokes, tilt error {tilt} deg, leaky: match {best[0]:.2f}, timing {best[1]*5:+d} ms, size {hp.std()/tx.std():.2f}x, wander stays inside {np.abs(hp).max():.2f} m")
