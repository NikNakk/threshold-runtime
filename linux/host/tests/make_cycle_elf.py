#!/usr/bin/env python3
# Copyright 2026, Nick Kennedy
# SPDX-License-Identifier: BSL-1.0
"""Create two tiny owned AArch64 ELF libraries, with cyclic imports and ctors.
No compiler, linker, system libraries or game inputs are needed.
"""
import argparse
from pathlib import Path
import struct

def adr(register, pc, target):
    delta=(target-pc)&0x1fffff
    return 0x10000000 | ((delta&3)<<29) | ((delta>>2)<<5) | register

def image(path, side):
    data=bytearray(0x4b00)
    def put(offset,fmt,*values):struct.pack_into('<'+fmt,data,offset,*values)
    strings=b'\0'
    names={}
    for name in ['libcycle_a.so','libcycle_b.so','get_a','get_b','result_a']:
        names[name]=len(strings);strings+=name.encode()+b'\0'
    data[0x4100:0x4100+len(strings)]=strings
    symbols=[('',0,0,0)]
    if side=='a':symbols += [('get_a',0x1000,8,1),('result_a',0x1020,12,1),('get_b',0,0,0)]
    else:symbols += [('get_b',0x1020,12,1),('get_a',0,0,0)]
    for i,(name,value,size,section) in enumerate(symbols):
        put(0x4200+24*i,'IBBHQQ',names.get(name,0),0x12 if i else 0,0,section,value,size)
    put(0x4300,'II',1,len(symbols)) # DT_HASH supplies symbol count
    # Export get_a returns 77; the state getter reads memory written by ctor.
    put(0x1000,'II',0x52800000 | (77<<5),0xd65f03c0)
    put(0x1020,'III',adr(16,0x1020,0x4610),0xb9400200,0xd65f03c0)
    # Constructor: preserve LR, call imported peer, store its value, restore LR.
    put(0x1080,'IIIIIIII',0xa9bf7bfd,adr(16,0x1084,0x4600),0xf9400210,
        0xd63f0200,adr(16,0x1090,0x4610),0xb9000200,0xa8c17bfd,0xd65f03c0)
    put(0x4500,'QQq',0x4400,1027,0x1080) # RELATIVE init-array pointer
    put(0x4518,'QQq',0x4600,((len(symbols)-1)<<32)|1026,0) # GLOB_DAT import
    dynamic=[(1,names['libcycle_b.so' if side=='a' else 'libcycle_a.so']),
             (5,0x4100),(10,len(strings)),(6,0x4200),(11,24),(4,0x4300),
             (25,0x4400),(27,8),(7,0x4500),(8,48),(9,24),(0,0)]
    for i,(tag,value) in enumerate(dynamic):put(0x4000+i*16,'qQ',tag,value)
    ident=b'\x7fELF'+bytes([2,1,1,0])+bytes(8)
    put(0,'16sHHIQQQIHHHHHH',ident,3,183,1,0,64,0x4800,0,64,56,3,64,3,0)
    put(64,'IIQQQQQQ',1,5,0,0,0,0x2000,0x2000,0x4000)
    put(120,'IIQQQQQQ',1,6,0x4000,0x4000,0x4000,0x1000,0x1000,0x4000)
    put(176,'IIQQQQQQ',2,6,0x4000,0x4000,0x4000,len(dynamic)*16,len(dynamic)*16,8)
    put(0x4840,'IIQQQQIIQQ',0,1,6,0x1000,0x1000,0x100,0,0,4,0)
    put(0x4880,'IIQQQQIIQQ',0,1,3,0x4000,0x4000,0x700,0,0,8,0)
    path.write_bytes(data)

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('output',type=Path)
    args=parser.parse_args();args.output.mkdir(parents=True,exist_ok=False)
    for side in ['a','b']:image(args.output/f'libcycle_{side}.so',side)
