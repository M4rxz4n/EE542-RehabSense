import build as B,numpy as np,sys,json,warnings
from sklearn.metrics import f1_score,confusion_matrix
Z=B.Z;CL=B.CL
DATA=B.R.HERE.parents[1]/'data/sleeve_reps'; F=DATA/'live-20261209-P1.txt'
D=B.load(F); SKIP={54,55}
K=[d for d in D if d['lost']<=.4 and d['gap']<=1.0 and d['n'] not in SKIP and d['f'][1]>0 and not(d['e']['dur'] and abs(d['f'][1]-d['e']['dur'])>1.5)and d['f'][0]>55]
y=np.array([CL.index(d['label']) for d in K]);X=np.array([d['f'] for d in K],float)
def aug(D,n,seed):
    g=np.random.default_rng(seed);XX=[];yy=[]
    for d in D:
        for _ in range(n):
            f=B.feats(B.vary(d['Q'],g))[0]
            if f[1]>0.5 and f[0]>50: XX.append(f);yy.append(CL.index(d['label']))
    return np.array(XX,float),np.array(yy)
def empty():
    b=Z.SleeveModel(Z.BASE_C.read_text()); 
    for a in('root','tree_class','v','f','ml','l','r'): setattr(b,a,getattr(b,a)[:0])
    return b
def train(X,y,cols,rounds=60):
    Z.USABLE[:]=cols;Z.ROUNDS=rounds;Z.RATE=.15;Z.DEPTH=3
    return Z.boost(np.zeros((len(X),5)),X,y)
def predict(tr,X): return Z.SleeveModel(Z.add_trees(empty(),tr,'t')).raw(X)
def folds(y,k=5):
    """whole consecutive stretches of each label, never neighbours split at random"""
    f=np.zeros(len(y),int)
    for c in set(y):
        i=np.where(y==c)[0]
        for q,p in enumerate(np.array_split(i,k)): f[p]=q
    return f
