import struct, sys, os
sys.path.insert(0, os.path.dirname(__file__))
from pk import load
class R:
    def __init__(s,b,p=0): s.b=b;s.p=p
    def u8(s): v=s.b[s.p]; s.p+=1; return v
    def raw(s,n):
        if s.p+n>len(s.b): raise EOFError
        v=s.b[s.p:s.p+n]; s.p+=n; return v
    def var(s):
        v=0;sh=0
        while True:
            x=s.u8(); v|=(x&0x7f)<<sh; sh+=7
            if not x&0x80: return v
    def zz(s):
        v=s.var(); return (v>>1)^-(v&1)
    def string(s):
        n=s.var(); return s.raw(n)
    def li32(s): return struct.unpack('<i',s.raw(4))[0]
    def lu16(s): return struct.unpack('<H',s.raw(2))[0]
    def li16(s): return struct.unpack('<h',s.raw(2))[0]
    def lf32(s): return struct.unpack('<f',s.raw(4))[0]
    def li64(s): return struct.unpack('<q',s.raw(8))[0]
    def left(s): return len(s.b)-s.p
def image(r):
    w=r.li32();h=r.li32();n=r.var();r.raw(n);return (w,h)
def skin(r):
    r.string(); r.string(); image(r)
    n=r.var()
    for _ in range(n):
        image(r); r.var(); r.lf32(); r.var()
    image(r)
    for _ in range(5): r.string()
    r.u8(); r.raw(4)
    n=r.var()
    for _ in range(n):
        r.string(); r.string(); r.raw(16); r.u8(); r.string()
    n=r.var()
    for _ in range(n):
        r.string(); r.raw(16)
    for _ in range(5): r.u8()
    r.string(); r.string()
def playerlist(b):
    r=R(b); r.var()  # header
    n=r.var(); out=[]
    for _ in range(n):
        t=r.var(); legacy=r.u8()
        if t==1:
            uuid=r.raw(16); uid=r.zz(); name=r.string(); r.string(); r.string(); r.string(); r.li32()
            skin(r); r.u8(); r.u8(); r.u8(); r.raw(4)
            out.append(('add',uuid,uid,name))
        else:
            out.append(('rem',r.raw(16)))
    return out, r.left()
def itemv4(r):
    nid=r.li16()
    cnt=r.lu16(); meta=r.var(); has=r.u8()
    if has: r.zz()
    brid=r.var(); ln=r.var(); r.raw(ln)
    return nid
def metadata(r, legacy):
    n=r.var()
    ents=[]
    for _ in range(n):
        key=r.var(); typ=r.var()
        if legacy: r.u8()
        if key==0 or key==92: v=r.zz()  # flags zigzag64
        elif typ==0: v=r.u8()
        elif typ==1: v=r.li16()
        elif typ==2: v=r.zz()
        elif typ==3: v=r.lf32()
        elif typ==4: v=r.string()
        elif typ==5: raise ValueError('nbt')
        elif typ==6: r.zz();r.zz();r.zz();v=None
        elif typ==7: v=r.zz()
        elif typ==8: r.raw(12); v=None
        else: raise ValueError('type %d'%typ)
        ents.append((key,typ,v))
    return ents
def props(r):
    n=r.var()
    for _ in range(n): r.var(); r.zz()
    n=r.var()
    for _ in range(n): r.var(); r.lf32()
def addplayer(b,legacy=False):
    r=R(b); r.var()
    uuid=r.raw(16); name=r.string(); rid=r.var(); chat=r.string()
    pos=struct.unpack('<3f',r.raw(12)); vel=struct.unpack('<3f',r.raw(12)); pit,yaw,hy=struct.unpack('<3f',r.raw(12))
    item=itemv4(r); gm=r.zz()
    md=metadata(r,legacy); props(r)
    uid=r.li64(); perm=r.u8(); cperm=r.u8()
    n=r.u8()
    for _ in range(n):
        r.lu16(); r.raw(4); r.raw(4); r.raw(12)
    n=r.var()
    for _ in range(n):
        r.zz(); r.zz(); r.u8(); r.u8(); r.u8(); r.raw(4)
    # passenger_of_block option
    has=r.u8()
    if has: r.zz();r.zz();r.zz(); r.raw(12); r.raw(8); r.u8()
    dev=r.string()
    dos=None
    if r.left()>=4: dos=r.li32()
    return dict(uuid=uuid,name=name,rid=rid,pos=pos,item=item,gm=gm,md=md,uid=uid,perm=perm,left=r.left(),dev=dev,dos=dos)
if __name__=='__main__':
    d=os.path.join(os.environ['LOCALAPPDATA'],'ma4','Replays')
    f=os.path.join(d,'ma4-replay-20261208-160858.ma4pkt')
    r=load(f)
    ok=bad=0
    for i,(t,pid,b) in enumerate(r['pk']):
        if pid==0x3f:
            try:
                out,left=playerlist(b)
                print('PL',i,len(out),'left',left, 'adds',sum(1 for o in out if o[0]=='add'))
            except Exception as e:
                print('PL FAIL',i,repr(e))
    for legacy in (False,True):
        ok=bad=0
        for i,(t,pid,b) in enumerate(r['pk']):
            if pid==0x0c:
                try:
                    a=addplayer(b,legacy)
                    if a['left']==0: ok+=1
                    else: bad+=1; 
                    if legacy==False and ok+bad<=2: print(a)
                except Exception as e:
                    bad+=1
                    if bad<3: print('AP FAIL',i,repr(e))
        print('legacy',legacy,'addplayer ok',ok,'bad',bad)
