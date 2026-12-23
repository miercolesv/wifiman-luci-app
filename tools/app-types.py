# Prints a Go type of a library (arm64) with its fields, given the address of the type:
#   app-types.py <library.so> <address>...     needs pyelftools
import sys,struct
from elftools.elf.elffile import ELFFile
p=sys.argv[1]; d=open(p,'rb').read(); e=ELFFile(open(p,'rb'))
segs=[(s['p_vaddr'],s['p_offset'],s['p_filesz']) for s in e.iter_segments() if s['p_type']=='PT_LOAD']
rel={}
for s in e.iter_sections():
    if s['sh_type']=='SHT_RELA':
        for r in s.iter_relocations():
            if r['r_info_type']==1027: rel[r['r_offset']]=r['r_addend']
def rd(v,n):
    for a,o,z in segs:
        if a<=v<a+z: return d[o+v-a:o+v-a+n]
def ptr(v): return rel.get(v) or struct.unpack('<Q',rd(v,8))[0]
def name(v):
    b=rd(v,300); f=b[0]; n=b[1]; i=2
    if n&0x80: n=(n&0x7f)|(b[2]<<7); i=3
    s=b[i:i+n].decode('latin1'); i+=n; t=''
    if f&2:
        m=b[i]; i+=1
        t=b[i:i+m].decode('latin1')
    return s,t
def st(v,ind=0):
    kind=rd(v+23,1)[0]&31
    print(' '*ind,hex(v),'kind',kind,'size',struct.unpack('<Q',rd(v,8))[0])
    if kind==22: return st(ptr(v+48),ind+2)
    if kind!=25: return
    arr=ptr(v+56); n=struct.unpack('<Q',rd(v+64,8))[0]
    for i in range(n):
        f=arr+24*i; nm=name(ptr(f)); t=ptr(f+8); k=rd(t+23,1)[0]&31
        print(' '*(ind+2),nm,'kind',k); 
        if k in(22,25): st(t,ind+4)
for a in sys.argv[2:]: st(int(a,16))
