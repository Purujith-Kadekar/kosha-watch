"""PC re-creation of Espressif sv_tdnn_tiny from the shipped .espdl (quantised weights, float activations: NOT bit exact)."""
import os,sys,numpy as np
HERE=os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0,HERE+'/deps/ppq/esp_ppq/parser/espdl')
from FlatBuffers.Dl.Model import Model
def load(path):
    g=Model.GetRootAs(open(path,'rb').read()[16:],0).Graph(); W={}
    for i in range(g.InitializerLength()):
        t=g.Initializer(i); dims=[t.Dims(k) for k in range(t.DimsLength())]; dt=t.DataType()
        raw=b''.join(bytes(t.RawData(j).Bytes(k) & 255 for k in range(16)) for j in range(t.RawDataLength()))
        ex=np.array([t.Exponents(k) for k in range(t.ExponentsLength())],float)
        n=int(np.prod(dims)) if dims else 1
        ty={1:np.float32,3:np.int8,5:np.int16,6:np.int32,7:np.int64}[dt]
        a=np.frombuffer(raw,ty)[:n].astype(np.float64)
        tag=(t.DocString() or b'').decode()
        if 'WC' in tag and len(dims)>1:     # ESP-DL SIMD layout, e.g. "(N/16)WC16": output channels interleaved in blocks
            B=int(tag.rsplit('WC',1)[1]); out=dims[-1]
            a=np.moveaxis(a.reshape([out//B]+dims[:-1]+[B]),0,-2)
        a=a.reshape(dims or [1])
        if len(ex)==1: a=a*2**ex[0]
        elif len(ex)>1: a=a*2**ex          # per output channel = last axis
        W[t.Name().decode()]=a
    return W
class Net:
    def __init__(self,path,int8_out=False):
        self.int8_out=int8_out
        W=self.W=load(path)
        self.conv=[(W[f'onnx::Conv_{w}'],W[f'onnx::Conv_{w+1}'],d) for w,d in ((86,1),(89,2),(92,3),(95,1),(98,1))]
    def __call__(self,feat):                       # [T,80]
        x=feat
        for w,b,d in self.conv:
            K=w.shape[0]; T=x.shape[0]-d*(K-1)
            x=np.maximum(sum(x[k*d:k*d+T]@w[k] for k in range(K))+b,0)
        m=x.mean(0); s=np.sqrt(x.var(0,ddof=1)+1e-7)
        h=np.concatenate([m,s])
        w=self.W['/xvec/seg_1/Gemm_weight']; w=w.reshape(w.shape[-2],w.shape[-1])
        h=np.maximum(h@w+self.W['/xvec/seg_1/Gemm_bias'],0)
        y=h@self.W['xvec.seg_2.weight'].reshape(512,512)+self.W['xvec.seg_2.bias']
        return np.clip(np.round(y*16),-128,127)/16 if self.int8_out else y     # output exponent -4, as on the chip
