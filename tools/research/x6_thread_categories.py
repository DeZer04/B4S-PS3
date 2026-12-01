#!/usr/bin/env python3
"""Per-category CPU ms/frame (user and sys separately) from an x6_battle.sh run dir.
Usage: x6_thread_categories.py RUN_DIR MAIN_TID   (MAIN_TID = the pid line of the run's .out file)
Categories: main, named PPU threads (from run.log), pool (3-6 ms/frame each: the SPU task pool on the X6), big:<tid>, other."""
import sys,re,os
d=sys.argv[1]; main=sys.argv[2]
def snap(p):
    o={}
    for l in open(p,errors='replace'):
        f=l.split()
        if len(f)>=3 and f[1].isdigit() and f[2].isdigit(): o[f[0]]=(int(f[1]),int(f[2]))
    return o
c0=snap(d+'/cpu0.txt'); c1=snap(d+'/cpu1.txt')
flips=int(re.search(r'flips\[[^]]*\]=(\d+)',open(d+'/result.txt').read()).group(1))
log=open(d+'/run.log',errors='replace').read()
names={}
for m in re.finditer(r"\[THREAD (\d+)\] host thread started.*?hosttid=(\d+)",log): names[m.group(2)]='PPU'+m.group(1)
rows=[]
for t,(u1,s1) in c1.items():
    if t=='PROC': continue
    u0,s0=c0.get(t,(0,0))
    rows.append((t,(u1-u0)*10/flips,(s1-s0)*10/flips))
rows.sort(key=lambda r:-(r[1]+r[2]))
cat={}
for t,u,s in rows:
    tot=u+s
    if t==main: k='main'
    elif t in names: k='ppu:'+names[t]
    elif tot>3.0 and tot<6.0 : k='pool(~4.5)'
    elif tot>=6: k='big:'+t
    else: k='other'
    a=cat.setdefault(k,[0,0,0]); a[0]+=u; a[1]+=s; a[2]+=1
P=c1['PROC'];P0=c0['PROC']
print('flips',flips,'PROC u %.1f s %.1f ms/frame'%((P[0]-P0[0])*10/flips,(P[1]-P0[1])*10/flips))
for k,v in sorted(cat.items(),key=lambda kv:-(kv[1][0]+kv[1][1])):
    print('%-28s n=%3d user %6.1f sys %6.1f total %6.1f'%(k,v[2],v[0],v[1],v[0]+v[1]))
