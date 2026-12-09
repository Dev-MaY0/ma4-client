import ctypes, struct, sys, os, glob
from ctypes import wintypes
cab = ctypes.WinDLL('Cabinet')
COMPRESS_ALGORITHM_XPRESS_HUFF = 4
CreateDecompressor = cab.CreateDecompressor
CreateDecompressor.argtypes=[wintypes.DWORD, ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)]
Decompress = cab.Decompress
Decompress.argtypes=[ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
def load(path):
    b=open(path,'rb').read()
    magic,ver,snap,count,dur,raw,comp=struct.unpack('<IIIIIQQ',b[:36])
    assert magic==0x4B50344D
    hdr=36 if ver<2 else 44  # v2 adds the marker count + a reserved word
    h=ctypes.c_void_p()
    assert CreateDecompressor(COMPRESS_ALGORITHM_XPRESS_HUFF,None,ctypes.byref(h))
    out=ctypes.create_string_buffer(raw)
    used=ctypes.c_size_t()
    src=b[hdr:hdr+comp]
    ok=Decompress(h,src,len(src),out,raw,ctypes.byref(used))
    assert ok and used.value==raw
    data=out.raw
    pk=[];p=0
    while p+10<=len(data):
        t,pid,ln=struct.unpack('<IHI',data[p:p+10]);p+=10
        pk.append((t,pid,data[p:p+ln]));p+=ln
    return dict(ver=ver,snap=snap,count=count,dur=dur,pk=pk)
if __name__=='__main__':
    d=os.path.join(os.environ['LOCALAPPDATA'],'ma4','Replays')
    for f in sorted(glob.glob(d+'/*.ma4pkt')):
        r=load(f)
        from collections import Counter
        c=Counter(pid for _,pid,_ in r['pk'])
        print(os.path.basename(f),r['ver'],'snap',r['snap'],'n',len(r['pk']),'dur',r['dur'])
        print(' ',{hex(k):v for k,v in sorted(c.items())})
