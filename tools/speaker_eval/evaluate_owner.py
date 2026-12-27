#!/usr/bin/env python3
"""Score YOUR recordings.  Layout (any WAV rate, mono or stereo; one "Hi ESP" per file):
     recordings/owner/*.wav          20+ of you; the first 5 by name enrol, the rest are tests
     recordings/others/<name>/*.wav  other people saying "Hi ESP" (with their permission)
     recordings/replay/*.wav         a recording of you, played from a speaker and recorded again
   python3 evaluate_owner.py recordings [float|int8|w8a16]     (int8 / w8a16 = S3 quantisation, needs torch + esp-ppq)"""
import sys,glob,os,numpy as np
from scipy.io import wavfile
from scipy.signal import resample_poly
import evaluate as E
def read(p):
    fs,x=wavfile.read(p)
    if x.dtype.kind=='i': x=x.astype(np.float64)/np.iinfo(x.dtype).max
    elif x.dtype.kind=='u': x=(x.astype(np.float64)-128)/128
    if x.ndim>1: x=x[:,0]
    if fs!=16000: x=resample_poly(x,16000,fs)
    return E.trim(x.astype(np.float64)).astype(np.float32)
def main(root,mode):
    if mode=='float':
        net=E.esp_tdnn.Net(E.ESPDL)
        def emb(x):
            y=np.tile(x,23920//len(x)+1)[:23920]; m=E.fbank(y,1.0,'hamming'); return net(m-m.mean(0))
    else:
        import convert_s3; emb=convert_s3.build(148,mode)[1]
    own=sorted(glob.glob(root+'/owner/*.wav'))
    if len(own)<10: sys.exit('need at least 10 owner files (5 to enrol, the rest to test)')
    c=E.norm(sum(E.norm(emb(read(p))) for p in own[:5])); sc=lambda p:float(c@E.norm(emb(read(p))))
    G=np.array([sc(p) for p in own[5:]]); I=np.array([sc(p) for p in sorted(glob.glob(root+'/others/*/*.wav'))])
    R=np.array([sc(p) for p in sorted(glob.glob(root+'/replay/*.wav'))])
    print(f'model={mode}  trials: owner {len(G)}, others {len(I)}, replay {len(R)}')
    print(f'owner scores min/median {G.min():.3f}/{np.median(G):.3f}')
    if not len(I): sys.exit('no files in others/: cannot measure false accepts')
    print(f'other people max/median {I.max():.3f}/{np.median(I):.3f}\nthreshold  owner-locked-out  others-let-in  replay-let-in')
    for t in sorted({round(float(v),2) for v in np.quantile(np.concatenate([G,I]),np.linspace(.3,.98,12))}):
        print(f'{t:8.2f}  {int((G<t).sum()):6d}/{len(G):<8d}  {int((I>=t).sum()):6d}/{len(I):<6d}  '+(f'{int((R>=t).sum())}/{len(R)}' if len(R) else 'not tested'))
    print('Few recordings give indicative numbers only.')
if __name__=='__main__': main(sys.argv[1], sys.argv[2] if len(sys.argv)>2 else 'float')
