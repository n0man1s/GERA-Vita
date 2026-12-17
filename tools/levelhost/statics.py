#!/usr/bin/env python3
# statics.py <binary> <file.c> : the writable file-scope statics of one source in the host build (name size), in order
import sys,subprocess
exe,src=sys.argv[1],sys.argv[2]
secs={}
for l in subprocess.run(['readelf','-SW',exe],capture_output=True,text=True).stdout.split('\n'):
    l=l.replace('[ ','[')
    p=l.split()
    if len(p)>7 and p[0].startswith('[') and p[0][1:-1].isdigit():
        secs[p[0][1:-1]]='W' in p[7] if len(p)>7 else False
cur=''
for l in subprocess.run(['readelf','-sW',exe],capture_output=True,text=True).stdout.split('\n'):
    p=l.split()
    if len(p)<8: continue
    if p[3]=='FILE': cur=p[7]; continue
    if cur==src and p[3]=='OBJECT' and p[4]=='LOCAL' and secs.get(p[6]) and '.' not in p[7]:
        print(p[7],int(p[2],0) if p[2].startswith('0x') else int(p[2]))
