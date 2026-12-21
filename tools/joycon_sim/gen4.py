# Realistic Joy-Con session: arm swings about the shoulder (with the linear acceleration
# that adds), fast Gorilla Tag strokes, twists, tremor, a gyro offset that changes as the
# Joy-Con warms, gyro scale error, noise. Writes 0x30 reports + truth (controller -> world).
# usage: gen4.py side layout(A|B) start(hand|table) seconds out.bin truth.csv [seed]
import numpy as np, struct, sys
side=int(sys.argv[1]); layout=sys.argv[2]; start=sys.argv[3]; T=float(sys.argv[4]); out=sys.argv[5]; tout=sys.argv[6]
seed=int(sys.argv[7]) if len(sys.argv)>7 else 1
ideal=len(sys.argv)>8 and sys.argv[8]=='ideal'
rng=np.random.default_rng(seed)
def qmul(a,b):
    w1,x1,y1,z1=a; w2,x2,y2,z2=b
    return np.array([w1*w2-x1*x2-y1*y2-z1*z2, w1*x2+x1*w2+y1*z2-z1*y2, w1*y2-x1*z2+y1*w2+z1*x2, w1*z2+x1*y2-y1*x2+z1*w2])
def conj(q): return np.array([q[0],-q[1],-q[2],-q[3]])
def rot(q,v): return qmul(qmul(q,[0,*v]),conj(q))[1:]
def ax(a,v): v=np.array(v,float); return np.array([np.cos(a/2),*(np.sin(a/2)*v)])
# controller axes (x right, y up, z back) -> sensor axes, for accel; gyro per layout
def acc_to_s(c): return np.array([-c[2],-c[0],c[1]]) if side==0 else np.array([-c[2],c[0],-c[1]])
def gyr_to_s(c):
    s=acc_to_s(c)
    if layout=='B': s=s*np.array([1,-1,-1])   # BetterJoy's layout: gyro Y and Z reversed
    return s
dt=0.005; N=int(T/dt)
t=np.arange(N)*dt
d=np.radians
# Smooth wandering + bursts of fast strokes (pump down/up at ~1.6 Hz), like Gorilla Tag.
def smooth(n,scale,speed):
    k=rng.normal(0,1,(6,)); f=rng.uniform(0.1,1.0,6)*speed; p=rng.uniform(0,6.3,6)
    return sum(k[i]*np.sin(2*np.pi*f[i]*t+p[i]) for i in range(6))*scale/2.5
yaw=smooth(6,d(40),0.35); pitch=d(-25)+smooth(6,d(25),0.35); roll=smooth(6,d(20),0.4)
burst=np.zeros(N)
for s0 in np.arange(6,T-3,9.0):  # a 3 s burst of strokes every 9 s
    m=(t>s0)&(t<s0+3); env=np.sin(np.pi*(t[m]-s0)/3)
    burst[m]=env*np.sin(2*np.pi*1.6*(t[m]-s0))
pitch=pitch+d(35)*burst; yaw=yaw+d(10)*burst
quiet=t<2.0   # the first 2 s: held still-ish (or lying on a table)
for a in (yaw,pitch,roll): a[quiet]=a[quiet][0] if False else a[quiet]*0+a[int(2/dt)]*(t[quiet]/2)**3
if start=='table':  # lies flat for 2 s, then is picked up smoothly over 1.5 s
    lift=np.clip((t-2.0)/1.5,0,1); lift=lift*lift*(3-2*lift)
    for a_ in (yaw,pitch,roll): a_[:]=a_*lift
# tremor (hand), not on the table
trem=np.zeros((N,3))
for k in range(3):
    for j in range(4):
        trem[:,k]+=d(rng.uniform(0.05,0.15))*np.sin(2*np.pi*rng.uniform(4,10)*t+rng.uniform(0,6.3))
    trem[:,k]+=smooth(6,d(1.5),2.0)   # slower unsteadiness
if start=='table': trem[quiet]=0
Q=np.array([qmul(qmul(ax(yaw[i],[0,1,0]),ax(pitch[i]+trem[i,0],[1,0,0])),ax(roll[i]+trem[i,2],[0,0,1])) for i in range(N)])
# make the heading tremor too
Q=np.array([qmul(ax(trem[i,1],[0,1,0]),Q[i]) for i in range(N)])
# body angular velocity: q' = 0.5 q w_body
wb=np.zeros((N,3))
for i in range(N-1):
    dq=qmul(conj(Q[i]),Q[i+1]);
    if dq[0]<0: dq=-dq
    ang=2*np.arccos(np.clip(dq[0],-1,1)); axis=dq[1:]/max(np.linalg.norm(dq[1:]),1e-12)
    wb[i]=axis*ang/dt
wb[-1]=wb[-2]
# hand position: shoulder + arm along -z of the controller (0.55 m), plus a little forearm
P=np.array([rot(Q[i],[0,0,-0.55]) for i in range(N)])
A=np.gradient(np.gradient(P,dt,axis=0),dt,axis=0)
if start=='table': A[quiet]=0
g=9.81
bias0=np.array(rng.uniform(-2.5,2.5,3)); bdrift=rng.uniform(-0.6,0.6,3)
scale=1+rng.uniform(-0.02,0.02,3)
if ideal: bias0[:]=0; bdrift[:]=0; scale[:]=1
import os
if os.environ.get('SCALE'): scale[:]=float(os.environ['SCALE'])
if os.environ.get('NOBIAS'): bias0[:]=0; bdrift[:]=0
reps=[]; buf=[]
for i in range(N):
    f_world=np.array([0,1,0])+A[i]/g          # what the accelerometer reads, in g ("up" at rest)
    acc_c=rot(conj(Q[i]),f_world)
    acc_s=acc_to_s(acc_c)+(0 if ideal else rng.normal(0,0.004,3))
    bias=d(bias0+bdrift*(t[i]/T))
    gyr_s=gyr_to_s(wb[i])*scale+bias+(0 if ideal else rng.normal(0,d(0.2),3))
    buf.append(struct.pack('<6h',*[int(np.clip(round(a/0.000244),-32768,32767)) for a in acc_s],
                           *[int(np.clip(round(x*180/np.pi/0.070),-32768,32767)) for x in gyr_s]))
    if len(buf)==3:
        r=bytearray(49); r[0]=0x30; r[13:49]=b''.join(buf); reps.append(bytes(r)); buf=[]
open(out,'wb').write(b''.join(reps))
# Factory calibration as the Joy-Con stores it: gyro zero point a little off (+-0.4 dps).
calerr=rng.normal(0,0.25,3) if not os.environ.get('CALERR') else np.full(3,float(os.environ['CALERR']))
org=[int(round((bias0[i]+calerr[i])/0.070)) for i in range(3)]
open(out+'.cal','wb').write(struct.pack('<12h',0,0,0,16384,16384,16384,*org,*[o+13371 for o in org]))
# truth per report (end of each report), as quaternion
with open(tout,'w') as fo:
    for k in range(len(reps)):
        q=Q[k*3+2]; fo.write(f"{(k+1)*0.015:.3f},{q[0]:.6f},{q[1]:.6f},{q[2]:.6f},{q[3]:.6f}\n")
print(f"side {side} layout {layout} start {start}: {len(reps)} reports, offset {bias0.round(2)} dps, drift {bdrift.round(2)}, max rate {np.degrees(np.abs(wb).max()):.0f} dps, max accel {np.abs(A).max()/g:.2f} g")
