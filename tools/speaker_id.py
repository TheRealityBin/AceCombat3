"""Voice-based speaker identification for subtitle cues.
Anchors = cue ranges where the dialogue itself names the speaker. Embeds every cue with a
speaker-verification model, builds per-character centroids, validates on held-out anchors,
then labels the rest. Output: lang/work/speaker_voice.tsv"""
import sys,json,numpy as np,sherpa_onnx; sys.path.insert(0,'tools'); import asr
MODEL=sys.argv[1] if len(sys.argv)>1 else '/home/claude/asr/spk/3dspeaker_speech_eres2net_base_sv_zh-cn_3dspeaker_16k.onnx'
ANCH={'Dision':[(1007,1053),(1072,1080),(752,776)],'Keith':[(777,784),(1081,1112)],'Erich':[(711,722),(729,733)],
      'Rena':[(1113,1129),(1273,1286)],'Fiona':[(1147,1151),(1156,1164),(1200,1206)],'Cynthia':[(1421,1431),(1139,1146)],
      'Park':[(1685,1697),(603,611)],'Simon':[(1720,1749),(1436,1449)],'Claxon':[(1626,1638)]}
cfg=sherpa_onnx.SpeakerEmbeddingExtractorConfig(model=MODEL,num_threads=2)
ex=sherpa_onnx.SpeakerEmbeddingExtractor(cfg)
rows=[l.rstrip('\n').split('\t') for l in open('lang/subtitles.tsv',encoding='utf-8') if l[0].isdigit()]
cache={}; emb={}
for r in rows:
    if r[8]!='radio': continue
    clip=int(r[1])
    if clip not in cache: cache[clip]=asr.load(f'audio/jp/{clip:03d}.wav')
    a=cache[clip]; s,e=float(r[2]),float(r[3])
    seg=a[int(s*16000):int(e*16000)]
    if len(seg)<16000*0.8: continue
    st=ex.create_stream(); st.accept_waveform(16000,seg); st.input_finished()
    v=np.array(ex.compute(st)); emb[int(r[0])]=v/np.linalg.norm(v)
np.save('/tmp/spk_emb.npy',{k:v for k,v in emb.items()},allow_pickle=True)
def ids(name): return [i for a,b in ANCH[name] for i in range(a,b+1) if i in emb]
# held-out validation: centroids from even ids, test on odd
names=list(ANCH)
def cents(sel): return {n:np.mean([emb[i] for i in sel(n)],0) for n in names}
C=cents(lambda n:[i for i in ids(n) if i%2==0])
ok=tot=0; conf={}
for n in names:
    for i in ids(n):
        if i%2==0: continue
        sims={m:float(emb[i]@C[m]/np.linalg.norm(C[m])) for m in names}; p=max(sims,key=sims.get)
        tot+=1; ok+=p==n; conf[(n,p)]=conf.get((n,p),0)+1
print('held-out accuracy %d/%d = %.1f%%'%(ok,tot,100*ok/tot))
print('confusions',{f'{a}->{b}':v for (a,b),v in conf.items() if a!=b})
C=cents(ids)
out=open('lang/work/speaker_voice.tsv','w',encoding='utf-8'); out.write('id\tvoice_best\tsim\tmargin\n')
for i,v in sorted(emb.items()):
    sims=sorted(((float(v@C[m]/np.linalg.norm(C[m])),m) for m in names),reverse=True)
    out.write(f'{i}\t{sims[0][1]}\t{sims[0][0]:.3f}\t{sims[0][0]-sims[1][0]:.3f}\n')
print('embedded',len(emb))
