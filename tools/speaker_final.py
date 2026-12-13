"""Combine voice embeddings + context guesses into final speaker names.
Writes lang/work/speaker_final.tsv (id, name, evidence)."""
import sys,numpy as np; sys.path.insert(0,'tools'); from speaker_id_anchors import ANCH
from collections import Counter,defaultdict
emb=np.load('/tmp/spk_emb.npy',allow_pickle=True).item(); res=np.load('/tmp/spk_res.npy',allow_pickle=True).item()
rows={int(l.split('\t')[0]):l.rstrip('\n').split('\t') for l in open('lang/subtitles.tsv',encoding='utf-8') if l[0].isdigit()}
guess={int(l.split('\t')[0]):l.split('\t')[1].strip() for l in open('lang/work/speaker_guesses.tsv',encoding='utf-8') if l[0].isdigit()}
CHARS=set(ANCH)
anchor={i:n for n,rs in ANCH.items() for a,b in rs for i in range(a,b+1)}
byclip=defaultdict(list)
for i,r in rows.items():
    if r[8]=='radio': byclip[int(r[1])].append(i)
clipname={}
for clip,ids in byclip.items():
    e=[i for i in ids if i in res and not rows[i][4]]
    gs={guess[i].rstrip('?') for i in ids if guess.get(i,'').rstrip('?') in CHARS}
    strong={res[i][0] for i in e if res[i][0] in CHARS and res[i][2]>=0.12}
    if len(gs)>=2 or len(strong)>=2: continue     # conversation, not a single-sender message
    if len(e)>=3:
        c=Counter(res[i][0] for i in e).most_common(1)[0]
        if c[0] in CHARS and c[1]/len(e)>=0.75: clipname[clip]=c[0]
final={}; why=Counter()
for i,r in rows.items():
    if r[8]!='radio' or r[4]: continue          # role-labelled or narration: leave
    if '—' in r[5] or ' - ' in r[6][1:]: continue   # two speakers inside one cue
    g=guess.get(i,'').rstrip('?'); v=res.get(i)
    if i in anchor: final[i]=(anchor[i],'anchor'); continue
    clip=int(r[1])
    if clip in clipname: final[i]=(clipname[clip],'clip-voice'); continue
    if v and v[0] in CHARS:
        if g==v[0]: final[i]=(g,'voice+context'); continue
        if not g and v[2]>=0.12: final[i]=(v[0],'voice-strong'); continue
for i,(n,w) in final.items(): why[w]+=1
named=len(final); radio=sum(1 for r in rows.values() if r[8]=='radio' and not r[4])
print('named',named,'of',radio,'unlabelled radio cues;',dict(why))
print(Counter(n for n,_ in final.values()))
with open('lang/work/speaker_final.tsv','w',encoding='utf-8') as o:
    o.write('id\tname\tevidence\n')
    for i in sorted(final): o.write(f'{i}\t{final[i][0]}\t{final[i][1]}\n')
# report guesses overruled
over=[(i,guess[i],final[i][0]) for i in final if guess.get(i,'').rstrip('?') not in ('',final[i][0])]
print('context guesses overruled by voice:',len(over)); print(over[:30])
