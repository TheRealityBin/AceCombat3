import sys,json; sys.path.insert(0,'tools'); import asr
which=sys.argv[1]; idx=json.load(open('audio/jp/index.json'))
rec=asr.sense() if which=='sense' else asr.whisper()
out={}
try: out=json.load(open(f'audio/jp/asr_{which}.json'))
except: pass
for e in idx:
    if e['type'] not in (3,5,9,10,11) or not e['secs'] or str(e['i']) in out: continue
    p=f"audio/jp/{e['i']:03d}.wav"
    if which=='whisper' and e['secs']>29:   # whisper window is 30 s: chunk
        import numpy as np; a=asr.load(p); parts=[]
        for k in range(0,len(a),16000*25):
            s=rec.create_stream(); s.accept_waveform(16000,a[k:k+16000*25]); rec.decode_stream(s); parts.append(s.result.text)
        out[str(e['i'])]=''.join(parts)
    else: out[str(e['i'])]=asr.run(rec,[p])[p]
    json.dump(out,open(f'audio/jp/asr_{which}.json','w'),ensure_ascii=False,indent=0)
print('done',len(out))
