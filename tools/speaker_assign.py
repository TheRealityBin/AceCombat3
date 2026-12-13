import sys,numpy as np
from collections import Counter,defaultdict
sys.path.insert(0,'tools')
emb=np.load('/tmp/spk_emb.npy',allow_pickle=True).item()
from speaker_id_anchors import ANCH
rows={int(l.split('\t')[0]):l.rstrip('\n').split('\t') for l in open('lang/subtitles.tsv',encoding='utf-8') if l[0].isdigit()}
roles=defaultdict(list)
for i,r in rows.items():
    if r[4] and i in emb: roles['role:'+r[4]].append(i)
classes={n:[i for a,b in ANCH[n] for i in range(a,b+1) if i in emb] for n in ANCH}
classes.update({k:v for k,v in roles.items() if len(v)>=8})
C={n:np.mean([emb[i] for i in v],0) for n,v in classes.items()}; C={n:c/np.linalg.norm(c) for n,c in C.items()}
names=list(C)
guess={}
for l in open('lang/work/speaker_guesses.tsv',encoding='utf-8'):
    c=l.rstrip('\n').split('\t')
    if c[0].isdigit(): guess[int(c[0])]=c[1]
res={}
for i,v in emb.items():
    s=sorted(((float(v@C[m]),m) for m in names),reverse=True); res[i]=(s[0][1],s[0][0],s[0][0]-s[1][0])
# agreement with context guesses (excluding anchors)
anc={i for v in classes.values() for i in v if True}
agree=Counter()
for i,g in guess.items():
    if i in res and i not in anc:
        b=res[i][0]; agree[(g.rstrip('?'),b)]+=1
tot=sum(agree.values()); same=sum(v for (g,b),v in agree.items() if g==b)
print('context guesses vs voice: %d/%d agree'%(same,tot))
for (g,b),v in sorted(agree.items(),key=lambda x:-x[1])[:25]: print(f'  guess {g:8s} voice {b:16s} {v}')
np.save('/tmp/spk_res.npy',res,allow_pickle=True)
