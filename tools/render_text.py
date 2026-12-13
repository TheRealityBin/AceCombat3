"""Render a string with the extracted game font (bitmap, 1:1 pixels, optional drop shadow)."""
import json
from PIL import Image
class GameFont:
    def __init__(s,d,style='text'):
        m=json.load(open(f'{d}/hudfont.json'))[style]; s.atlas=Image.open(f'{d}/hudfont.png').convert('L')
        s.h=m['height']; s.g={int(k):v for k,v in m['glyphs'].items()}; s.space=m['space']
    def adv(s,c):
        g=s.g.get(ord(c))
        if c==' ' or not g: return s.space
        return g['w']+1+g.get('lb',0)+g.get('adv',0)
    def width(s,t): return sum(s.adv(c) for c in t)
    def wrap(s,t,maxw):
        lines=[];cur=''
        for w in t.split(' '):
            n=(cur+' '+w).strip()
            if s.width(n)>maxw and cur: lines.append(cur); cur=w
            else: cur=n
        return lines+[cur]
    def draw(s,img,x,y,t,color=(255,255,255),shadow=(0,0,0)):
        for c in t:
            o=ord(c)
            if c==' ' or o not in s.g: x+=s.space; continue
            gl=s.g[o]; m=s.atlas.crop((gl['x'],gl['y'],gl['x']+gl['w'],gl['y']+s.h)); px=x+gl.get('lb',0)
            if shadow: img.paste(Image.new('RGB',m.size,shadow),(px+1,y+1),m)
            img.paste(Image.new('RGB',m.size,color),(px,y),m); x+=s.adv(c)
        return x
