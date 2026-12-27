import struct
def ctd(d):
    m,n,po,so=struct.unpack_from('<HHII',d,4); assert d[:4]==b'@CTD'
    P=struct.unpack_from('<%dI'%n,d,po)
    return dict(meta=d[16:po],s=[d[so+p:d.index(b'\0',so+p)] for p in P],P=P,so=so,raw=d)
