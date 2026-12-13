import struct
def bph(path):
    h=open(path,'rb').read(); n=struct.unpack('<I',h[16:20])[0]
    return [ (s>>29, (s&0x1fffffff)*4, o) for s,o in (struct.unpack('<II',h[20+8*i:28+8*i]) for i in range(n))]
def sph(path):
    h=open(path,'rb').read(); n=struct.unpack('<I',h[16:20])[0]
    return [ (s>>24, s&0xffffff, o) for s,o in (struct.unpack('<II',h[20+8*i:28+8*i]) for i in range(n))]
