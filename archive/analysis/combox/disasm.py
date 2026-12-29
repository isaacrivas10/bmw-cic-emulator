"""disasm.py ELF LENGTH: disassembly of the first LENGTH bytes of a Combox program with its strings and imports named, to ./<name>.dis (not in git).
Uses the running sh4qnx container, as ../cicroot/d.py"""
import sys,struct,re,subprocess,os
fn=sys.argv[1]; name=os.path.basename(fn); b=open(fn,'rb').read(); u=lambda o:struct.unpack_from('<I',b,o)[0]
ph=u(28); n=struct.unpack_from('<H',b,44)[0]; L=[];D=0
for i in range(n):
    t,o,v,p,fs,ms,fl,al=struct.unpack_from('<8I',b,ph+32*i)
    if t==1:L.append((v,o,fs))
    if t==2:D=o
off=lambda v:next((v-a+o for a,o,s in L if a<=v<a+s),None)
T={};d=D
while u(d):T.setdefault(u(d),u(d+4));d+=8
st,sy=off(T[5]),off(T[6]);imp={}
for i in range(u(off(T[4])+4)):
    nm,v,sz,inf,oth,sh=struct.unpack_from('<IIIBBH',b,sy+16*i)
    if v:imp[v]=b[st+nm:b.find(b'\0',st+nm)].decode()
def note(v):
    if v in imp:return 'IMPORT '+imp[v]
    o=off(v)
    if o is None:return ''
    s=b[o:o+140].split(b'\0')[0]
    if len(s)>2 and all(31<c<127 or c==10 for c in s):return repr(s.decode())
    return ''
subprocess.run(['docker','cp','-q',fn,'sh4qnx:/work/cbx_'+name],check=True)
OBJ='/opt/QNXsdk/host/linux/x86/usr/bin/sh-unknown-nto-qnx6.3.0-objdump'
txt=subprocess.run(['docker','exec','sh4qnx',OBJ,'-D','-b','binary','-m','sh4','--adjust-vma=0x%x'%L[0][0],'--stop-address=0x%x'%(L[0][0]+int(sys.argv[2],0)),'/work/cbx_'+name],capture_output=True,text=True).stdout
with open(name+'.dis','w') as f:
    for l in txt.splitlines():
        m=re.search(r'mov\.l\s+0x([0-9a-f]+),r\d+',l)
        if m:
            o=off(int(m[1],16))
            if o is not None:
                v=u(o); l=re.sub(r'\s*!.*','',l)+'  ; 0x%x %s'%(v,note(v))
        f.write(re.sub(r'\t[0-9a-f ]{5,12}\t','\t',l)+'\n')
