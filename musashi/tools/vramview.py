import struct,sys
BT=[[0,1,4,5,16,17,20,21],[2,3,6,7,18,19,22,23],[8,9,12,13,24,25,28,29],[10,11,14,15,26,27,30,31]]
CT=[0,1,4,5,8,9,12,13,2,3,6,7,10,11,14,15,16,17,20,21,24,25,28,29,18,19,22,23,26,27,30,31,32,33,36,37,40,41,44,45,34,35,38,39,42,43,46,47,48,49,52,53,56,57,60,61,50,51,54,55,58,59,62,63]
v=open(sys.argv[1],'rb').read(); fbp=int(sys.argv[2],0); fbw=int(sys.argv[3]); W=fbw*64; H=int(sys.argv[4])
out=bytearray()
for y in range(H):
  for x in range(W):
    pg=fbp+(y//32)*fbw+x//64; px,py=x%64,y%32
    w=pg*2048+BT[py//8][px//8]*64+CT[(py%8)*8+px%8]
    out+=v[w*4:w*4+3]
open(sys.argv[5],'wb').write(b'P6\n%d %d\n255\n'%(W,H)+out)
print(sum(out))
