import struct
def fnv1a(data):
    h=0x811c9dc5
    for b in data:
        h^=b; h=(h*0x01000193)&0xffffffff
    return h
def s32(x): return x-(1<<32) if x>=1<<31 else x
def nbt_str(s): 
    b=s.encode(); return struct.pack('<H',len(b))+b
def state_nbt(name,states,root_named=True,with_version=None):
    out=b'\x0a'+nbt_str('')
    out+=b'\x08'+nbt_str('name')+nbt_str(name)
    out+=b'\x0a'+nbt_str('states')
    for k in sorted(states):
        v=states[k]
        if isinstance(v,bool): out+=b'\x01'+nbt_str(k)+bytes([1 if v else 0])
        elif isinstance(v,int): out+=b'\x03'+nbt_str(k)+struct.pack('<i',v)
        else: out+=b'\x08'+nbt_str(k)+nbt_str(v)
    out+=b'\x00'
    out+=b'\x00'
    return out
def h(name,states={}): return s32(fnv1a(state_nbt(name,states)))
if __name__=='__main__':
    print('air',h('minecraft:air'))
    print('stone',h('minecraft:stone'))
    print('bedrock',h('minecraft:bedrock',{'infiniburn_bit':False}))
    print('dirt',h('minecraft:dirt',{'dirt_type':'normal'}))
    print('grass',h('minecraft:grass_block'))
    print('targets',[-604749536,1741778478,-2108756090,-567203660,-547680429,494521430])
