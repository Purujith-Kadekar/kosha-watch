#!/usr/bin/env python3
"""Fixed-phrase speaker verification on the PC. 5 enrolment repetitions, one threshold for everybody.
   AudioMNIST stands in for "Hi ESP": same words for every speaker, 1 recording session (so OPTIMISTIC)."""
import glob,sys,json,numpy as np, onnxruntime as ort, kaldi_native_fbank as knf
from scipy.io import wavfile
from scipy.signal import resample_poly
from scipy.fft import dct
import esp_tdnn
SR=16000; SPK=[f'{i:02d}' for i in range(1,25)]; ENR=range(0,5); TST=range(5,20)
PHRASES={'0.6s':'7','1s':'71','2s':'7139','3s':'713905'}
ESPDL=esp_tdnn.HERE+'/deps/esp-dl/models/speaker_verification/models/p4/sv_tdnn_tiny_3s.espdl'
def trim(x):
    e=np.array([np.sqrt(np.mean(x[i:i+160]**2)+1e-12) for i in range(0,len(x)-160,160)])
    on=np.where(e>e.max()*0.03)[0]
    return x[max(on[0]-3,0)*160:(on[-1]+4)*160]
CACHE={}
def word(s,d,r):
    k=(s,d,r)
    if k not in CACHE:
        fs,x=wavfile.read(f'{esp_tdnn.HERE}/deps/amn/{s}/{d}_{s}_{r}.wav'); x=x.astype(np.float64)/32768
        CACHE[k]=trim(resample_poly(x,1,fs//SR) if fs!=SR else x).astype(np.float32)
    return CACHE[k]
def phrase(s,n,r): return np.concatenate([word(s,d,r) for d in PHRASES[n]])
def fbank(x,scale=1.0,window='povey',dim=80,low=20):
    o=knf.FbankOptions(); o.frame_opts.samp_freq=SR; o.frame_opts.dither=0; o.frame_opts.window_type=window
    o.mel_opts.num_bins=dim; o.mel_opts.low_freq=low
    f=knf.OnlineFbank(o); f.accept_waveform(SR,(x*scale).tolist()); f.input_finished()
    return np.stack([f.get_frame(i) for i in range(f.num_frames_ready)])
def onnx_model(path):
    s=ort.InferenceSession(path,providers=['CPUExecutionProvider']); md=s.get_modelmeta().custom_metadata_map
    if md.get('framework')=='nemo':
        def f(x):
            x=np.append(x[0],x[1:]-0.97*x[:-1])
            o=knf.FbankOptions(); o.frame_opts.samp_freq=SR; o.frame_opts.dither=0; o.frame_opts.window_type='hann'
            o.frame_opts.preemph_coeff=0; o.frame_opts.remove_dc_offset=False; o.mel_opts.num_bins=80
            o.mel_opts.low_freq=0; o.mel_opts.is_librosa=True
            k=knf.OnlineFbank(o); k.accept_waveform(SR,x.tolist()); k.input_finished()
            m=np.stack([k.get_frame(i) for i in range(k.num_frames_ready)])
            m=(m-m.mean(0))/(m.std(0)+1e-5)
            return s.run(['embs'],{'audio_signal':m.T[None].astype(np.float32),'length':np.array([len(m)],np.int64)})[0][0]
        return f
    scale=1.0 if md.get('normalize_samples')=='1' else 32768.0
    def f(x):
        m=fbank(x,scale); m-=m.mean(0)
        return s.run(None,{s.get_inputs()[0].name:m[None].astype(np.float32)})[0][0]
    return f
def esp_model(mode):
    net=esp_tdnn.Net(ESPDL,int8_out=True); N=299*160+400
    def f(x):
        if mode=='zero-pad':   y=np.zeros(N,np.float32); y[:min(len(x),N)]=x[:N]      # what the component does
        else:                  y=np.tile(x,N//len(x)+1)[:N]
        m=fbank(y,1.0,'hamming'); m-=m.mean(0)
        return net(m)
    return f
def mfcc(x):
    m=fbank(x,32768.0,'hamming',40); c=dct(m,norm='ortho',axis=1)[:,1:14]; return (c-c.mean(0))/(c.std(0)+1e-6)
import ctypes
_L=ctypes.CDLL(esp_tdnn.HERE+'/deps/libdtw.so'); _L.dtw.restype=ctypes.c_double
def dtw(a,b):
    a=np.ascontiguousarray(a,np.float64); b=np.ascontiguousarray(b,np.float64)
    return _L.dtw(a.ctypes.data_as(ctypes.c_void_p),len(a),b.ctypes.data_as(ctypes.c_void_p),len(b),a.shape[1])
norm=lambda v:v/(np.linalg.norm(v)+1e-9)
def noisy(x,kind,snr,rng,s,idx):
    if kind=='white': n=rng.standard_normal(len(x))
    else:            # babble: 6 other people's words on top of each other
        n=np.zeros(len(x))
        for _ in range(6):
            o=SPK[(SPK.index(s)+1+rng.integers(23))%24]; w=word(o,'0',int(rng.integers(20)))
            n+=np.roll(np.tile(w,len(x)//len(w)+1)[:len(x)],int(rng.integers(len(x))))
    g=np.sqrt(np.mean(x**2)/(np.mean(n**2)+1e-12)/10**(snr/10))
    return (x+g*n).astype(np.float32)
def eer(g,i):
    th=np.sort(np.concatenate([g,i])); i_s=np.sort(i); g_s=np.sort(g)
    frr=np.searchsorted(g_s,th,'left')/len(g); far=1-np.searchsorted(i_s,th,'left')/len(i)
    k=np.argmin(np.abs(frr-far)); return (frr[k]+far[k])/2,th[k]
def at_far(g,i,t):
    th=np.quantile(i,1-t); return float((g<th).mean())
def run(name,n,conds):
    if name=='mfcc-dtw':
        enr={s:[mfcc(phrase(s,n,r)) for r in ENR] for s in SPK}
        emb=mfcc; score=lambda s,t:-min(dtw(e,t) for e in enr[s])
    else:
        emb=esp_model(name.split(':')[1]) if name.startswith('esp') else onnx_model(esp_tdnn.HERE+'/deps/models/'+name)
        cen={s:norm(sum(norm(emb(phrase(s,n,r))) for r in ENR)) for s in SPK}
        score=lambda s,t:float(cen[s]@norm(t))
    out={}; th=None
    for cond in conds:
        rng=np.random.default_rng(1); G=[]; I=[]
        for s in SPK:
            for r in TST:
                x=phrase(s,n,r)
                if cond!='clean': x=noisy(x,cond[:5] if cond.startswith('white') else 'babble',int(cond.split('@')[1]),rng,s,r)
                t=emb(x)
                # DTW is slow: impostors against one probe in five
                for o in SPK:
                    if o==s: G.append(score(o,t))
                    elif name!='mfcc-dtw' or r%5==0: I.append(score(o,t))
        G=np.array(G); I=np.array(I)
        if cond=='clean':
            e,th=eer(G,I)
            out[cond]=dict(eer=float(e),frr_at_far1=at_far(G,I,.01),frr_at_far01=at_far(G,I,.001),genuine=len(G),impostor=len(I),threshold=float(th))
            th1=float(np.quantile(I,.99))
        else: out[cond]=dict(eer=float(eer(G,I)[0]),frr=float((G<th1).mean()),far=float((I>=th1).mean()))
    return out
if __name__=='__main__':
    name,n=sys.argv[1],sys.argv[2]; conds=sys.argv[3].split(',')
    print(json.dumps(dict(model=name,phrase=n,res=run(name,n,conds))),flush=True)
