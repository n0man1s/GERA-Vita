#!/usr/bin/env python3
# sym.py <binary> < host output: the @0x... addresses as function (file:line), one addr2line run
import sys,re,subprocess
exe=sys.argv[1]; txt=sys.stdin.read()
addrs=sorted(set(re.findall(r'@(0x[0-9a-f]+)',txt)))
m={}
if addrs:
    out=subprocess.run(['addr2line','-f','-s','-e',exe]+addrs,capture_output=True,text=True).stdout.split('\n')
    for k,a in enumerate(addrs): m[a]='%s (%s)'%(out[2*k],out[2*k+1])
sys.stdout.write(re.sub(r'@(0x[0-9a-f]+)',lambda x:m.get(x.group(1),x.group(0)),txt))
