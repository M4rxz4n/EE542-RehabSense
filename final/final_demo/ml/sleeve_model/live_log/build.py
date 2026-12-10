import sys;sys.path.insert(0,str(__import__('pathlib').Path(__file__).resolve().parents[2]))
import rebuild as R,numpy as np,re,json
from sleeve_model import sleeve as Z
CL=Z.CLASSES;FE=Z.FEATURES
GOOD=[FE.index(n) for n in('duration_s','conc_vel_max','ecc_vel_max','vel_cv','dev_max','dev_mean','dev_at_peak','env_mean','env_max','env_area','env_per_deg','act_frac','act_longest_s')]
def vel(a,dt):
    v=np.zeros(len(a));al=dt/(1/(2*np.pi*5)+dt)
    for j in range(1,len(a)): v[j]=v[j-1]+al*((a[j]-a[j-1])/dt-v[j-1])
    return v
def cut(S,i,dur):
    """Raw samples of one rep, and the share of it lost to radio gaps. dur = the sleeve's own duration (s) or None."""
    e=min(i,len(S))-1
    k=e
    while S[k,1]<30 and S[e,0]-S[k,0]<3000: k-=1
    en=k
    while en<e and S[en,1]>=20: en+=1
    t1=S[en,0]+max(0,(S[en,1]-19)/.12 if S[en,1]<40 else 250)         # run the last few degrees down to 19
    if dur: t0=t1-dur*1000
    else:
        j=k
        while j>0 and S[j-1,1]>25 and S[j,0]-S[j-1,0]<2500: j-=1
        t0=S[j,0]
    W=S[(S[:,0]>=t0-1000)&(S[:,0]<=S[en,0])]
    W=W[~((W[:,0]<t0-60)&(W[:,1]>25))]
    tail=W[-1].copy(); tail[0]=t1; tail[1]=19; W=np.vstack([W,tail]) if W[-1,1]>19 else W
    I=W[W[:,0]>=t0-60]; g=np.diff(np.r_[t0,I[:,0]]); lost=g[g>250].sum()/max(t1-t0,1)
    return W,lost,g.max()/1000
def rep50(W):                                                       # raw samples -> 100 Hz signals
    t=np.arange(W[0,0],W[-1,0]+1,10.); ip=lambda c:np.interp(t,W[:,0],W[:,c])
    return np.stack([ip(1),ip(2)/100,ip(5),np.round(ip(4))],1)
def feats(Q):
    ang=Q[:,0]; n=len(Q);pk=int(ang.argmax())
    dn=np.where(ang[pk:]<20)[0]; stop=pk+dn[0] if len(dn) else n-1
    up=np.where(ang[:pk+1]<=25)[0]; st=up[-1] if len(up) else 0
    lo=max(0,st-100); bl=np.where(ang[lo:st+1]<20)[0]; fr=lo+bl[-1] if len(bl) else lo
    z=np.zeros(n);B=np.stack([ang,vel(ang,.01),Q[:,1],Q[:,2],z,z,Q[:,3],np.full(n,np.nan)],1)[fr:stop+1][::2]
    return R.feats(B,min((st-fr)//2,len(B)-1)),B
def vary(Q,g):                                                      # one synthetic variation of a real rep
    n=len(Q);m=int(n*g.uniform(.8,1.25)); u=np.linspace(0,1,m)
    w=u+g.uniform(-.06,.06)*np.sin(np.pi*u)*np.sin(np.pi*u*g.uniform(1,2)); w=np.clip(w,0,1)*(n-1)
    o=np.stack([np.interp(w,np.arange(n),Q[:,c]) for c in range(4)],1)
    sm=lambda s:np.convolve(g.normal(0,1,m+40),np.ones(41)/41,'same')[20:20+m]*6.4*s if m else 0
    o[:,0]=np.clip(o[:,0]*g.uniform(.9,1.1)+sm(.6),0,150)
    o[:,1]=np.clip(o[:,1]*g.uniform(.7,1.4)+np.abs(g.normal(0,.006,m)),0,1.5)
    o[:,2]=np.clip(o[:,2]*g.uniform(.88,1.12)+g.uniform(-3,3)+sm(.8),0,None)
    on=o[:,3]>.5; k=int(g.integers(0,12)); ke=np.ones(2*k+1)
    if k: on=(np.convolve(on,ke,'same')>0) if g.random()<.5 else (np.convolve(on,ke,'same')>=2*k+1)
    o[:,3]=on; return o
def load(p):
    S,ev=R.parse(open(p,errors='replace')); durs=[float(m[1]) if (m:=re.search(r'duration=([\d.]+)',l)) else None for l in open(p,errors='replace') if re.search(r'^# (REP \d+ +peak|NOT COUNTED)',l)]
    assert len(durs)==len(ev)
    for e,d in zip(ev,durs): e['dur']=d
    seg=[('clean',20),('shoulder',10),('trunk',10),('momentum',13),('passive',24)]; lab=[c for c,n in seg for _ in range(n)]
    out=[]
    for n,(e,l) in enumerate(zip(ev,lab)):
        W,lost,gap=cut(S,e['i'],e.get('dur')); Q=rep50(W);f,B=feats(Q); out.append(dict(n=n+1,label=l,now=e['cls'],Q=Q,f=f,B=B,e=e,lost=lost,gap=gap))
    return out
