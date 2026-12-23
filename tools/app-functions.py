# Lists calls and strings of the functions of a Go library (arm64) whose name matches:
#   app-functions.py <library.so> <pattern>...     needs pyelftools and capstone
import sys,re
from elftools.elf.elffile import ELFFile
from capstone import *
p=sys.argv[1]; pats=sys.argv[2:]
f=open(p,'rb'); e=ELFFile(f); data=open(p,'rb').read()
segs=[(s['p_vaddr'],s['p_offset'],s['p_filesz']) for s in e.iter_segments() if s['p_type']=='PT_LOAD']
def rd(v,n):
    for a,o,z in segs:
        if a<=v<a+z: return data[o+v-a:o+v-a+n]
    return b''
st=e.get_section_by_name('.symtab')
syms={}; L=[]
for s in st.iter_symbols():
    if s['st_info']['type']=='STT_FUNC' and s['st_size']: syms[s['st_value']]=s.name; L.append((s.name,s['st_value'],s['st_size']))
md=Cs(CS_ARCH_ARM64,CS_MODE_ARM)
for n,a,z in L:
    if not any(re.search(q,n) for q in pats): continue
    print('\n###',n,z)
    regs={}
    for i in md.disasm(rd(a,z),a):
        o=i.op_str; note=''
        if i.mnemonic=='bl':
            t=int(o[1:],16); note=syms.get(t,'?')
            if not re.search('morestack|gcWriteBarrier|panicIndex',note): print('  call',note)
            continue
        m=re.match(r'(x\d+), #(0x[0-9a-f]+)',o)
        if i.mnemonic=='adrp' and m: regs[m[1]]=int(m[2],16); continue
        m=re.match(r'(x\d+), (x\d+), #(0x[0-9a-f]+|\d+)$',o)
        if i.mnemonic=='add' and m and m[2] in regs:
            v=regs[m[2]]+int(m[3],0); s=rd(v,70)
            # string header?
            q=''.join(chr(c) if 32<=c<127 else '.' for c in s)
            print('   ref',hex(v),q); regs.pop(m[2],None); continue
        m=re.match(r'[xw]\d+, #(-?0x[0-9a-f]+|-?\d+)$',o)
        if i.mnemonic in('mov','movz','cmp','movk') and m: print('     ',i.mnemonic,o,int(m[1],0))
        elif i.mnemonic=='orr' and 'zr' in o: print('     ',i.mnemonic,o)
