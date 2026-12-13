"""Whisper-medium second opinion on flagged ([?]) cues. Writes audio/jp/recheck_whisper.json {id: text}."""
import sys,json; sys.path.insert(0,'tools'); import asr
rows=[l.rstrip('\n').split('\t') for l in open('lang/subtitles.tsv',encoding='utf-8') if l[0].isdigit()]
flag=[r for r in rows if '[?]' in r[6] or '[?]' in r[5]]
out={}
try: out=json.load(open('audio/jp/recheck_whisper.json'))
except: pass
rec=asr.whisper()
for r in flag:
    if r[0] in out: continue
    a=asr.load(f"audio/jp/{int(r[1]):03d}.wav"); s=max(0,float(r[2])-0.2); e=float(r[3])+0.2
    # include one second of context either side, whisper handles it
    seg=a[int(max(0,s-1.0)*16000):int((e+1.0)*16000)]
    st=rec.create_stream(); st.accept_waveform(16000,seg); rec.decode_stream(st); out[r[0]]=st.result.text
    json.dump(out,open('audio/jp/recheck_whisper.json','w'),ensure_ascii=False,indent=0)
print('done',len(out),'of',len(flag))
