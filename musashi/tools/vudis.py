import struct,sys
UP={0x1C:'mulq',0x1D:'maxi',0x1E:'muli',0x1F:'minii',0x20:'addq',0x21:'maddq',0x22:'addi',0x23:'maddi',0x24:'subq',0x25:'msubq',0x26:'subi',0x27:'msubi',0x28:'add',0x29:'madd',0x2A:'mul',0x2B:'max',0x2C:'sub',0x2D:'msub',0x2E:'opmsub',0x2F:'mini'}
BC='xyzw'
def dest(w,sh=21): d=(w>>sh)&0xF; return ''.join(c for i,c in enumerate('xyzw') if d&(8>>i))
def up(w):
    op=w&0x3F; ft=(w>>16)&31; fs=(w>>11)&31; fd=(w>>6)&31; d=dest(w)
    flags=''.join(f for f,b in (('I',31),('E',30),('M',29),('D',28),('T',27)) if w>>b&1)
    if op<0x1C:
        n=['add','sub','madd','msub','max','mini','mul'][op>>2]+BC[op&3]
        s='%s.%s vf%d,vf%d,vf%d%s'%(n,d,fd,fs,ft,BC[op&3])
    elif op<0x30: s='%s.%s vf%d,vf%d,vf%d'%(UP[op],d,fd,fs,ft)
    elif op>=0x3C:
        sp=((w>>6)&0x1F)<<2|(w&3)
        if sp<0x10: s='%sa%s.%s ACC,vf%d,vf%d%s'%(['add','sub','madd','msub'][sp>>2],BC[sp&3],d,fs,ft,BC[sp&3])
        elif sp<0x14: s='itof%d.%s vf%d,vf%d'%([0,4,12,15][sp&3],d,ft,fs)
        elif sp<0x18: s='ftoi%d.%s vf%d,vf%d'%([0,4,12,15][sp&3],d,ft,fs)
        elif sp<0x1C: s='mula%s.%s ACC,vf%d,vf%d%s'%(BC[sp&3],d,fs,ft,BC[sp&3])
        else:
            m={0x1C:'mulaq',0x1D:'abs',0x1E:'mulai',0x1F:'clipw',0x20:'addaq',0x21:'maddaq',0x22:'addai',0x23:'maddai',0x24:'subaq',0x25:'msubaq',0x26:'subai',0x27:'msubai',0x28:'adda',0x29:'madda',0x2A:'mula',0x2C:'suba',0x2D:'msuba',0x2E:'opmula',0x2F:'nop'}
            n=m.get(sp,'up2_%x'%sp)
            s='nop' if n=='nop' else '%s.%s vf%d,vf%d'%(n,d,fs,ft)
    else: s='up_%x'%op
    return s,flags
LO1={0x00:'lq',0x01:'sq',0x04:'ilw',0x05:'isw',0x08:'iaddiu',0x09:'isubiu',0x10:'fceq',0x11:'fcset',0x12:'fcand',0x13:'fcor',0x14:'fseq',0x15:'fsset',0x16:'fsand',0x17:'fsor',0x18:'fmeq',0x1A:'fmand',0x1B:'fmor',0x1C:'fcget',0x20:'b',0x21:'bal',0x24:'jr',0x25:'jalr',0x28:'ibeq',0x29:'ibne',0x2C:'ibltz',0x2D:'ibgtz',0x2E:'iblez',0x2F:'ibgez'}
LS2={0x30:'move',0x31:'mr32',0x34:'lqi',0x35:'sqi',0x36:'lqd',0x37:'sqd',0x38:'div',0x39:'sqrt',0x3A:'rsqrt',0x3B:'waitq',0x3C:'mtir',0x3D:'mfir',0x3E:'ilwr',0x3F:'iswr',0x40:'rnext',0x41:'rget',0x42:'rinit',0x43:'rxor',0x64:'mfp',0x68:'xtop',0x69:'xitop',0x6C:'xgkick',0x70:'esadd',0x71:'ersadd',0x72:'eleng',0x73:'erleng',0x74:'eatanxy',0x75:'eatanxz',0x76:'esum',0x78:'esqrt',0x79:'ersqrt',0x7A:'ercpr',0x7B:'waitp',0x7C:'esin',0x7D:'eatan',0x7E:'eexp'}
def lo(w,pc):
    if w==0x8000033C: return 'nop'
    op=w>>25; ft=(w>>16)&31; fs=(w>>11)&31; fd=(w>>6)&31; d=dest(w)
    imm11=w&0x7FF; simm11=imm11-0x800 if imm11&0x400 else imm11
    if op==0x40:
        f=w&0x3F
        if f>=0x3C:
            sp=((w>>6)&0x1F)<<2|(w&3)
            n=LS2.get(sp,'lo2_%x'%sp)
            return '%s.%s ft=%d fs=%d (fsf=%s ftf=%s)'%(n,d,ft,fs,BC[(w>>21)&3],BC[(w>>23)&3])
        n={0x30:'iadd',0x31:'isub',0x32:'iaddi',0x34:'iand',0x35:'ior'}.get(f,'lo1_%x'%f)
        if f==0x32: return 'iaddi vi%d,vi%d,%d'%(ft,fs,((w>>6)&31)-32 if (w>>6)&16 else (w>>6)&31)
        return '%s vi%d,vi%d,vi%d'%(n,fd,fs,ft)
    n=LO1.get(op,'lo_%x'%op)
    if op in (0x20,0x21,0x28,0x29,0x2C,0x2D,0x2E,0x2F):
        return '%s vi%d,vi%d -> 0x%04x'%(n,ft,fs,(pc+8+simm11*8)&0x3fff)
    if op in (0x00,0x01,0x04,0x05):
        return '%s.%s vf/vi%d, %d(vi%d)'%(n,d,ft,simm11*16 if False else simm11,fs)
    if op in (0x08,0x09):
        im=((w>>10)&0x7800)|(w&0x7FF); return '%s vi%d,vi%d,%d'%(n,ft,fs,im)
    if op in (0x24,0x25): return '%s vi%d'%(n,fs)
    return '%s 0x%x'%(n,w&0xFFFFFF)
d=open(sys.argv[1],'rb').read()
a=int(sys.argv[2],16); b=int(sys.argv[3],16)
for pc in range(a,b,8):
    l,u=struct.unpack_from('<II',d,pc)
    us,fl=up(u)
    ls=lo(l,pc) if not (u>>31)&1 else 'I=%f'%struct.unpack('<f',struct.pack('<I',l))[0]
    print('%04x: %-5s %-36s | %s'%(pc,fl,us,ls))
