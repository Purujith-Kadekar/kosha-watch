"""Weights recovered from Espressif's P4 .espdl (MIT) -> PyTorch -> re-quantised for ESP32-S3 with esp-ppq."""
import sys,json,numpy as np,torch,torch.nn as nn
from torch.utils.data import DataLoader
import evaluate as E
from esp_ppq.api import espdl_quantize_torch
from esp_ppq.executor import TorchExecutor
W=E.esp_tdnn.load(E.ESPDL); t=lambda a:torch.tensor(np.asarray(a),dtype=torch.float32)
class XVec(nn.Module):
    def __init__(s,frames):
        super().__init__(); layers=[]
        for (w,b,d) in E.esp_tdnn.Net(E.ESPDL).conv:
            c=nn.Conv1d(w.shape[1],w.shape[2],w.shape[0],dilation=d); c.weight.data=t(w).permute(2,1,0).contiguous(); c.bias.data=t(b)
            layers+=[c,nn.ReLU()]
        s.f=nn.Sequential(*layers); T=frames-14; s.k=T/(T-1)
        s.a=nn.Linear(1600,512); s.a.weight.data=t(W['/xvec/seg_1/Gemm_weight'].reshape(1600,512)).T.contiguous(); s.a.bias.data=t(W['/xvec/seg_1/Gemm_bias'])
        s.b=nn.Linear(512,512); s.b.weight.data=t(W['xvec.seg_2.weight'].reshape(512,512)).T.contiguous(); s.b.bias.data=t(W['xvec.seg_2.bias'])
    def forward(s,x):
        h=s.f(x); m=h.mean(dim=2,keepdim=True); d=h-m; v=(d*d).mean(dim=2,keepdim=True)*s.k
        p=torch.cat([m,torch.sqrt(v+1e-7)],dim=1).flatten(1)
        return s.b(torch.relu(s.a(p)))
def feats(x,frames):
    N=(frames-1)*160+400; y=np.tile(x,N//len(x)+1)[:N]; m=E.fbank(y,1.0,'hamming'); m-=m.mean(0)
    return torch.tensor(m.T[None].copy(),dtype=torch.float32)
def build(frames,quant):
    """Returns (float_embed, s3_quantised_embed). quant: 'int8' or 'w8a16'. Also writes deps/sv_tiny_*.espdl."""
    net=XVec(frames).eval()
    cal=[feats(E.phrase(f'{s}',n,r),frames)[0] for s in range(25,33) for n in ('1s','2s') for r in range(6)]
    g=espdl_quantize_torch(net,f'{E.esp_tdnn.HERE}/deps/sv_tiny_{frames}f_s3_{quant}.espdl',DataLoader(cal,batch_size=1),calib_steps=len(cal),
        input_shape=[1,80,frames],target='esp32s3',num_of_bits=8,quant_type=None if quant=='int8' else quant,
        export_test_values=True,error_report=False,verbose=0)
    q=TorchExecutor(g,device='cpu')
    return (lambda x:net(feats(x,frames))[0].detach().numpy()), (lambda x:q.forward(feats(x,frames))[0][0].cpu().detach().numpy())
if __name__=='__main__':
    frames=int(sys.argv[1]); Q=sys.argv[2] if len(sys.argv)>2 else 'int8'
    fl,qt=build(frames,Q)
    def replay(x,rng):     # SIMULATED: small loudspeaker band-pass + synthetic room tail + light noise
        from scipy.signal import butter,sosfilt,fftconvolve
        y=sosfilt(butter(4,[300,6500],'bandpass',fs=16000,output='sos'),x)
        ir=rng.standard_normal(3200)*np.exp(-np.arange(3200)/600)*0.08; ir[0]=1
        y=fftconvolve(y,ir)[:len(x)]; y*=np.sqrt(np.mean(x**2)/np.mean(y**2)); return E.noisy(y.astype(np.float32),'white',30,rng,'01',0)
    for tag,emb,multi in (('float',fl,False),(Q,qt,False),((Q+'+noisy-enrol'),qt,True)):
        rng=np.random.default_rng(7); cen={}
        for s in E.SPK:
            v=[]
            for r in E.ENR:
                x=E.phrase(s,'1s',r); v.append(E.norm(emb(x)))
                if multi: v+= [E.norm(emb(E.noisy(x,k,snr,rng,s,r))) for k,snr in (('white',15),('babble',15))]
            cen[s]=E.norm(sum(v))
        th=None; line=[tag]; rng=np.random.default_rng(1)
        for cond in ('clean','white@20','white@10','babble@10','replay'):
            G=[];I=[]
            for s in E.SPK:
                for r in E.TST:
                    x=E.phrase(s,'1s',r)
                    if cond=='replay': x=replay(x,rng)
                    elif cond!='clean': x=E.noisy(x,'white' if cond.startswith('white') else 'babble',int(cond.split('@')[1]),rng,s,r)
                    v=E.norm(emb(x))
                    for o in E.SPK: (G if o==s else I).append(float(cen[o]@v))
            G=np.array(G);I=np.array(I)
            if th is None: th=float(np.quantile(I,.99)); line.append(f'threshold {th:.3f}')
            line.append(f'{cond}: EER {100*E.eer(G,I)[0]:.1f} locked-out {100*(G<th).mean():.0f}% let-in {100*(I>=th).mean():.1f}%')
        print(' | '.join(line),flush=True)
