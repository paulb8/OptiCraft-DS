#!/bin/sh
# Summarises the last run's debug.log: large allocations resolved to function
# names (needs a build made with ALLOC_TRACE=<bytes>), checkpoints and errors.
W="$(cd "$(dirname "$0")/../.." && pwd)"
R="${DSRUN:-$W/.dsrun}"
"$W/tools/ds/log.sh" > "$R/debug.log"
A2L=/opt/devkitpro/devkitARM/bin/arm-none-eabi-addr2line
python3 - "$W" "$A2L" "$R" <<'PY'
import re,subprocess,sys
W,a2l,R=sys.argv[1:4]
lines=open(R+"/debug.log",errors='replace').read().split('\n')
addrs=sorted({m.group(1) for l in lines for m in [re.search(r'from (0x[0-9a-f]+)',l)] if m}|{'0x'+x for l in lines if '] held ' in l for x in re.search(r'by ([0-9a-f]+),([0-9a-f]+)',l).groups() if x not in ('0','1')})
names={}
if addrs:
    out=subprocess.run([a2l,'-C','-f','-e',W+'/src/dsi/build/OptiCraftDS.elf']+[hex(int(a,16)-1) for a in addrs],capture_output=True,text=True).stdout.split('\n')
    for i,a in enumerate(addrs): names[a]=out[2*i][:70]+' @'+out[2*i+1].split('/')[-1]
for l in lines:
    m=re.search(r'\[alloc\] (\S+) (\d+) -> \S+ from (0x[0-9a-f]+) heap=(\d+)KB',l)
    if m: print(f'  {m.group(1):8} {int(m.group(2))//1024:5}K heap={m.group(4):>5}K  {names[m.group(3)]}')
    elif (t:=re.search(r'\[alloc\] top (\d+) bytes in (\d+) allocs from (0x[0-9a-f]+)',l)): print(f'    top {int(t.group(1))//1024:5}K in {t.group(2):>6} allocs  {names[t.group(3)]}')
    elif (h:=re.search(r'\[alloc\] held (\d+) bytes in (\d+) blocks by ([0-9a-f]+),([0-9a-f]+)',l)): print(f'    held {int(h.group(1))/1024:7.1f}K in {h.group(2):>6} blocks  {names.get("0x"+h.group(3),"?")}  <  {names.get("0x"+h.group(4),"?")}')
    elif 'holders:' in l: print(l[:170])
    elif re.search(r'checkpoint|\]\[E\]|\]\[W\]|ceiling|worldload|CRASH',l): print(l[:170])
print('--- last lines'); print('\n'.join(x[:170] for x in lines[-6:]))
PY
