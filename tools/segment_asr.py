"""Split each radio clip at pauses into subtitle cues and transcribe each cue with SenseVoice.
Output: audio/jp/cues.json  {clip: [[start,end,text],...]}"""
import sys,json,numpy as np; sys.path.insert(0,'tools'); import asr
def segments(a,sr=16000,fr=320,min_sil=0.45,max_len=6.5,min_len=1.2):
    n=len(a)//fr
    if n==0: return [(0,len(a)/sr)]
    rms=np.sqrt((a[:n*fr].reshape(n,fr)**2).mean(1)+1e-12); db=20*np.log10(rms)
    thr=max(db.max()-35, np.percentile(db,20)+6)
    voiced=db>thr; segs=[]; i=0
    while i<n:
        if not voiced[i]: i+=1; continue
        j=i; sil=0
        while j<n:
            if voiced[j]: sil=0
            else:
                sil+=1
                if sil*fr/sr>=min_sil: break
            j+=1
        e=j-sil; segs.append([i,e]); i=j
    out=[]
    for s,e in segs:  # split overlong at quietest frame
        while (e-s)*fr/sr>max_len:
            lo=s+int(3.0*sr/fr); hi=s+int(max_len*sr/fr); k=lo+int(np.argmin(db[lo:hi])); out.append([s,k]); s=k
        out.append([s,e])
    merged=[]
    for s,e in out:
        if merged and ((e-s)*fr/sr<min_len or (s-merged[-1][1])*fr/sr<0.6) and (e-merged[-1][0])*fr/sr<=max_len: merged[-1][1]=e
        else: merged.append([s,e])
    return [(max(0,s*fr/sr-0.1),min(len(a)/sr,e*fr/sr+0.15)) for s,e in merged]
if __name__=='__main__':
    idx=json.load(open('audio/jp/index.json')); rec=asr.sense(); out={}
    try: out=json.load(open('audio/jp/cues.json'))
    except: pass
    types=set(int(t) for t in sys.argv[1].split(','))
    for e in idx:
        k=str(e['i'])
        if e['type'] not in types or k in out or not e['secs']: continue
        a=asr.load(f"audio/jp/{e['i']:03d}.wav"); cues=[]
        for s,t in segments(a):
            st=rec.create_stream(); st.accept_waveform(16000,a[int(s*16000):int(t*16000)]); rec.decode_stream(st)
            txt=st.result.text.replace(' ','')
            if txt and txt not in ('。','？'): cues.append([round(s,2),round(t,2),txt])
        out[k]=cues; json.dump(out,open('audio/jp/cues.json','w'),ensure_ascii=False,indent=0)
    print('done',len(out))
