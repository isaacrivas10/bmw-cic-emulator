"""imports.py PROGRAM LIB...: the functions PROGRAM imports that none of the LIBs has"""
import sys,struct
def dyn(fn):
    b=open(fn,'rb').read(); u=lambda o:struct.unpack_from('<I',b,o)[0]; ph=u(28); n=struct.unpack_from('<H',b,44)[0]; L=[]; D=None
    for i in range(n):
        t,o,v,p,fs,ms,fl,al=struct.unpack_from('<8I',b,ph+32*i)
        if t==1: L.append((v,o,fs))
        if t==2: D=o
    off=lambda v:next((v-a+o for a,o,s in L if a<=v<a+s),None)
    T={}; d=D
    while u(d): T.setdefault(u(d),u(d+4)); d+=8
    st=off(T[5]); sy=off(T[6]); cnt=u(off(T[4])+4); U=[];DE=set()
    for i in range(1,cnt):
        nm,v,sz,inf,oth,sh=struct.unpack_from('<IIIBBH',b,sy+16*i); s=b[st+nm:b.find(b'\0',st+nm)].decode()
        (U.append(s) if sh==0 else DE.add(s))
    return U,DE
if __name__=='__main__':
    U,_=dyn(sys.argv[1]); have=set()
    for f in sys.argv[2:]:
        try: have|=dyn(f)[1]
        except Exception as e: print('ERR',f,e)
    m=[x for x in U if x not in have]; print(len(U),'imports',len(m),'missing'); print('\n'.join(m))
