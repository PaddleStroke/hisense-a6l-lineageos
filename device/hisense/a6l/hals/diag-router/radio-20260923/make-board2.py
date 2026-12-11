#!/usr/bin/env python3
"""Build an ath10k board-2.bin for the A6L WCN3990 from the stock modem-partition BDWLAN.* files.
Stock icnss naming: BDWLAN.Bxx -> board id 0xxx, BDWLAN.1xx -> board id 0x1xx, BDWLAN.BIN -> default.
ath10k (snoc/QMI) looks up "bus=snoc,qmi-board-id=<hex>,qmi-chip-id=<hex>" then "bus=snoc,qmi-board-id=<hex>".
The default file is also stored as board id ff (what ath10k uses when the firmware reports no board id).
usage: make-board2.py <IMAGE dir> <out board-2.bin>"""
import struct,sys,pathlib,hashlib
src=pathlib.Path(sys.argv[1]);out=pathlib.Path(sys.argv[2])
def ie(i,data):return struct.pack('<II',i,len(data))+data+bytes((-len(data))%4)
entries=[]
for f in sorted(src.iterdir()):
    n=f.name.upper()
    if not n.startswith('BDWLAN.'):continue
    ext=n.split('.',1)[1]
    if ext=='BIN':bid=0xff
    elif ext.startswith('B') and len(ext)==3:bid=int(ext[1:],16)
    elif len(ext)==3 and ext.isalnum():bid=int(ext,16)
    else:continue
    entries.append((bid,f))
blob=b'QCA-ATH10K-BOARD\0';blob+=bytes((-len(blob))%4)
seen=set()
for bid,f in sorted(entries,key=lambda e:(e[0]!=0xff,e[0])):
    if bid in seen:continue
    seen.add(bid);data=f.read_bytes();name=f'bus=snoc,qmi-board-id={bid:x}'.encode()
    blob+=ie(0,ie(0,name)+ie(1,data))
    print(f'{name.decode():32s} <- {f.name} {len(data)} {hashlib.sha256(data).hexdigest()[:16]}')
out.write_bytes(blob);print('board-2.bin',len(blob),hashlib.sha256(blob).hexdigest())
