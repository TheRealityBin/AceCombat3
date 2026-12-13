import struct,sys
from PIL import Image
def rgb(c):
    r=(c&31)<<3;g=((c>>5)&31)<<3;b=((c>>10)&31)<<3;a=0 if c==0 else 255
    return (r,g,b,a)
def tim2img(d,clut_index=0):
    fl=struct.unpack('<I',d[4:8])[0]; pm=fl&7; p=8; cl=None
    if fl&8:
        bl,cx,cy,cw,ch=struct.unpack('<IHHHH',d[p:p+12]); cl=struct.unpack(f'<{cw*ch}H',d[p+12:p+12+cw*ch*2]); p+=bl
    bl,x,y,w,h=struct.unpack('<IHHHH',d[p:p+12]); px=d[p+12:p+bl]
    need=w*h*2
    if len(px)<need: px=px+bytes(need-len(px))
    if pm==0:
        W=w*4; pal=cl[clut_index*16:clut_index*16+16]; im=Image.new('RGBA',(W,h))
        im.putdata([rgb(pal[(px[i//2]>>(4*(i&1)))&15]) for i in range(W*h)])
    elif pm==1:
        W=w*2; pal=cl[clut_index*256:clut_index*256+256]; im=Image.new('RGBA',(W,h)); im.putdata([rgb(pal[px[i]]) for i in range(W*h)])
    elif pm==2:
        im=Image.new('RGBA',(w,h)); im.putdata([rgb(v) for v in struct.unpack(f'<{w*h}H',px[:w*h*2])])
    else:
        W=w*2//3; im=Image.frombytes('RGB',(W,h),px[:W*h*3]).convert('RGBA')
    return im,(x,y,pm)
if __name__=='__main__':
    for a in sys.argv[1:]:
        im,info=tim2img(open(a,'rb').read()); print(a,im.size,info)
