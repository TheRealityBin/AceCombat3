"""Merge a translation batch (id, speaker, japanese_fixed, english) into lang/subtitles.tsv.
Only role speakers (HQ, Tanker, ...) are kept until characters are assigned by voice."""
import sys
KEEP={'HQ','Tanker','AWACS','Control','Briefing','Debrief','News','Guest','Ouroboros','Host','Panelist','Reporter','Global Way','Ad'}
T='lang/subtitles.tsv'; L=open(T,encoding='utf-8').read().rstrip('\n').split('\n')
upd={}
for f in sys.argv[1:]:
    for l in open(f,encoding='utf-8'):
        c=l.rstrip('\n').split('\t')
        if len(c)>=4 and c[0].isdigit(): upd[c[0]]=c
out=[];n=0
for l in L:
    c=l.split('\t')
    if c[0] in upd:
        u=upd[c[0]]; c[4]=u[1] if u[1] in KEEP else c[4]
        if u[2] and u[2]!='[?]': c[5]=u[2]
        c[6]=u[3]; n+=1
    out.append('\t'.join(c))
open(T,'w',encoding='utf-8').write('\n'.join(out)+'\n'); print('merged',n)
