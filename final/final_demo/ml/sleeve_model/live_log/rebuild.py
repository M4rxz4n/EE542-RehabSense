"""Rebuild the sleeve's per-rep features from a 20 Hz live log."""
import re,ctypes,numpy as np
import subprocess,tempfile,pathlib
HERE=pathlib.Path(__file__).resolve().parent; MODEL=HERE.parents[2]/'firmware/rehabsense_v9/src/ml/model'
_so=pathlib.Path(tempfile.mkdtemp())/'ext.so'      # the sleeve's own feature code, compiled for this computer
subprocess.run(['gcc','-O1','-shared','-fPIC','-I',str(MODEL),str(HERE/'ext.c'),str(MODEL/'rehab_ml_features.c'),'-lm','-o',str(_so)],check=True)
L=ctypes.CDLL(str(_so))
def feats(A,begin):
    A=np.ascontiguousarray(A,np.float32);f=np.zeros(26,np.float32)
    return f.copy() if L.feats(A.ctypes.data_as(ctypes.POINTER(ctypes.c_float)),len(A),int(begin),f.ctypes.data_as(ctypes.POINTER(ctypes.c_float)))==0 else f
def parse(lines):
    S=[];ev=[]
    for l in lines:
        l=re.sub(r'^\s*\d+ L ','',l.rstrip())
        if m:=re.match(r't:(\d+) ',l):
            kv=dict(re.findall(r'([a-z]+):(-?[\d.]+)',l)); S.append([int(m[1])]+[float(kv.get(k,0)) for k in('angle','emg','state','on','tilt')])
        elif m:=re.match(r'# ML (rep (\d+)|not counted): (?:(\w+) +(\d+)%|no verdict).*?(?:rules=(\S+))?',l): ev.append(dict(i=len(S),rep=int(m[2]) if m[2] else None,cls=m[3],pct=m[4],rules=(re.search(r'rules=(\S+)',l) or [0,None])[1]))
        elif m:=re.match(r'# MLF1 .* v=(\S+)',l): ev[-1]['v']=m[1].split(',')
        elif m:=re.match(r'# MLF2 .* v=(\S+)',l): ev[-1]['v']+=m[1].split(',')
    return np.array(S),ev
