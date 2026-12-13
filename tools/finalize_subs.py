"""Idempotent cleanup of lang/subtitles.tsv for display:
 - English: em dash -> ASCII ' - ' (game font is ASCII only)
 - display end extended for readability (>= 17 chars/s, min 1.2 s), never past next cue in same clip"""
import sys,re; sys.path.insert(0,'tools'); from render_text import GameFont
T='lang/subtitles.tsv'; L=open(T,encoding='utf-8').read().rstrip('\n').split('\n')
rows=[l.split('\t') for l in L]; body=[r for r in rows if r[0].isdigit()]
f=GameFont('assets/font','text')
for r in body:
    en=r[6]
    en=en.replace('–','-'); en=re.sub(r'^\s*—\s*','- ',en); en=re.sub(r'\s*—\s*',' - ',en); en=re.sub(r'  +',' ',en).strip()
    r[6]=en
for i,r in enumerate(body):
    s,e=float(r[2]),float(r[3]); txt=r[6].replace('[?]','').strip()
    want=max(1.2,len(txt)/17.0)
    nxt=body[i+1] if i+1<len(body) and body[i+1][1]==r[1] else None
    cap=float(nxt[2])-0.05 if nxt else s+want+0.5
    r[3]=f'{max(e,min(s+want,cap)):.2f}'
open(T,'w',encoding='utf-8').write('\n'.join('\t'.join(r) for r in rows)+'\n')
lines=[len(f.wrap(((r[4]+': ') if r[4] else '')+r[6].replace(' [?]','').replace('[?]',''),300)) for r in body]
na=[r[0] for r in body if any(ord(c)>126 for c in r[6])]
fast=sum(1 for r in body if len(r[6])/(float(r[3])-float(r[2]))>22)
print('max lines',max(lines),'| 3-line cues',lines.count(3),'| non-ascii',na,'| still >22cps',fast)
