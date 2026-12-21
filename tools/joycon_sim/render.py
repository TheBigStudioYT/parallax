# 60 s video: real Joy-Con direction vs the VR hand, before (v0.8.5) and now (v0.8.6).
import numpy as np, matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from matplotlib.animation import FFMpegWriter
J='/tmp/claude-0/s/904474791793/scratchpad/jt/'
new=np.loadtxt(J+'e2e.csv',delimiter=','); old=np.loadtxt(J+'e2e_old.csv',delimiter=',')
t=new[:,0]
def parts(d,h):
    c=1+h*12; return d[:,c+3:c+6], d[:,c+9:c+12]
def err(d,h):
    vf,tf=parts(d,h); return np.degrees(np.arccos(np.clip((vf*tf).sum(1),-1,1)))
E={k:[err(d,0),err(d,1)] for k,d in (('old',old),('new',new))}
bg='#14161c'; ink='#e8e8ea'; muted='#8a8f98'; teal='#2EC4B6'; coral='#FF6B5B'
plt.rcParams.update({'font.family':'DejaVu Sans','text.color':ink,'axes.labelcolor':muted,'xtick.color':muted,'ytick.color':muted})
fig=plt.figure(figsize=(12.8,7.2),dpi=100,facecolor=bg)
gs=fig.add_gridspec(2,3,width_ratios=[1,1,1.5],height_ratios=[1,1],left=0.04,right=0.98,top=0.84,bottom=0.08,wspace=0.25,hspace=0.35)
fig.text(0.04,0.94,'Joy-Cons: real direction (white) vs VR hand (colour), simulated 60 s Gorilla Tag session',fontsize=15,weight='bold')
fig.text(0.04,0.905,'Same Joy-Con data through each version\u2019s real code. Left Joy-Con teal, right coral. Top-down view: up = forward.',fontsize=10,color=muted)
rows=[('old','Before (v0.8.5)'),('new','Now (v0.8.6)')]
arts=[]
for r,(key,title) in enumerate(rows):
    d=old if key=='old' else new
    axs=[]
    for h in range(2):
        ax=fig.add_subplot(gs[r,h]); ax.set_facecolor('#1c1f27'); ax.set_xlim(-1.1,1.1); ax.set_ylim(-1.1,1.1); ax.set_aspect('equal'); ax.set_xticks([]); ax.set_yticks([])
        for s in ax.spines.values(): s.set_color('#2a2e38')
        ax.add_patch(plt.Circle((0,0),1,fill=False,color='#2a2e38'))
        ax.set_title(f"{title} \u2013 {'left' if h==0 else 'right'}",fontsize=11,color=ink,loc='left')
        tl,=ax.plot([],[],color='white',lw=3,solid_capstyle='round'); vl,=ax.plot([],[],color=teal if h==0 else coral,lw=6,alpha=0.85,solid_capstyle='round')
        td,=ax.plot([],[],'o',color='white',ms=5); vd,=ax.plot([],[],'o',color=teal if h==0 else coral,ms=9)
        tx=ax.text(-1.05,-1.05,'',fontsize=10,color=ink,va='bottom')
        axs.append((tl,vl,td,vd,tx))
    ax=fig.add_subplot(gs[r,2]); ax.set_facecolor('#1c1f27'); ax.set_xlim(0,60); ax.set_ylim(0,180 if key=='old' else 30)
    for s in ax.spines.values(): s.set_color('#2a2e38')
    ax.set_title(f"{title}: error (degrees)",fontsize=11,loc='left'); ax.set_xlabel('seconds')
    l0,=ax.plot([],[],color=teal,lw=1.4); l1,=ax.plot([],[],color=coral,lw=1.4); cur=ax.axvline(0,color=muted,lw=0.8)
    arts.append((d,key,axs,(l0,l1,cur)))
fps=20; writer=FFMpegWriter(fps=fps,bitrate=3000,codec='libx264',extra_args=['-pix_fmt','yuv420p'])
with writer.saving(fig,J+'joycon_test.mp4',dpi=100):
    for fi in range(int(60*fps)):
        i=min(len(t)-1,int(fi/fps/0.015))
        for d,key,axs,(l0,l1,cur) in arts:
            for h,(tl,vl,td,vd,tx) in enumerate(axs):
                vf,tf=parts(d,h)
                # top-down: x right, forward (-z) up; length shows how level it points
                tvec=(tf[i,0],-tf[i,2]); vvec=(vf[i,0],-vf[i,2])
                tl.set_data([0,tvec[0]],[0,tvec[1]]); vl.set_data([0,vvec[0]],[0,vvec[1]])
                td.set_data([tvec[0]],[tvec[1]]); vd.set_data([vvec[0]],[vvec[1]])
                e=E[key][h][i]; up=np.degrees(np.arcsin(np.clip(tf[i,1],-1,1)))
                tx.set_text(f"error {e:5.1f}\u00b0   tilt {up:+.0f}\u00b0")
            l0.set_data(t[:i],E[key][0][:i]); l1.set_data(t[:i],E[key][1][:i]); cur.set_xdata([t[i],t[i]])
        writer.grab_frame()
print('ok')
