#!/bin/sh
# Summarises the sampling profiler's dumps in the last run's debug.log (needs a
# build made with EXTRA_DEFINES=-DDSI_SAMPLE_PROFILE=1) as time per function.
#   tools/ds/prof.sh [FROM_LINE]      only count dumps after that log line
# Works on a log pulled off a real card too:  LOG=path/to/debug.log tools/ds/prof.sh
# The ELF must be the build that produced the log (ELF=path to use a kept one).
W="$(cd "$(dirname "$0")/../.." && pwd)"
R="${DSRUN:-$W/.dsrun}"
[ -n "$LOG" ] || { LOG="$R/debug.log"; "$W/tools/ds/log.sh" > "$LOG"; }
python3 - "${ELF:-$W/src/dsi/build/OptiCraftDS.elf}" "$LOG" "${1:-0}" <<'PY'
import re,subprocess,sys,bisect
elf,log,start=sys.argv[1],sys.argv[2],int(sys.argv[3])
nm=subprocess.run(['/opt/devkitpro/devkitARM/bin/arm-none-eabi-nm','-n','-C',elf],capture_output=True,text=True).stdout
syms=sorted({(int(a,16)&~1,n) for a,t,n in re.findall(r'^([0-9a-f]{8}) ([tTwW]) (.+)$',nm,re.M)})
addrs=[a for a,_ in syms]
def name(a):
    i=bisect.bisect_right(addrs,a)-1
    return re.sub(r"\(.*","",syms[i][1].replace("(anonymous namespace)::",""))[:60] if i>=0 else '?'
tot=bios=itcm=other=0; fn={}; inc={}
for l in open(log,errors='replace').read().split('\n')[start:]:
    m=re.search(r'\[prof\] samples=(\d+) bios=(\d+) itcm=(\d+) elsewhere=(\d+)',l)
    if m: t,b,i,o=map(int,m.groups()); tot+=t; bios+=b; itcm+=i; other+=o; continue
    m=re.search(r'\[prof\] at ([0-9a-f]{8}) (\d+)',l)
    if m:
        # a bucket is 256 bytes: charge it to the function at its middle
        k=name(int(m.group(1),16)+128); fn[k]=fn.get(k,0)+int(m.group(2))
    m=re.search(r'\[prof\] in ([0-9a-f]{8}) (\d+)',l)
    if m:
        k=name(int(m.group(1),16)+64); inc[k]=max(inc.get(k,0),0)+int(m.group(2))
if not tot: sys.exit('no profiler dumps in '+log)
listed=sum(fn.values())
print(f'{tot} samples (~{tot/1009:.0f} s).  BIOS (waiting for vblank, divide/sqrt): {100*bios/tot:.1f}%   ITCM: {100*itcm/tot:.1f}%   outside main RAM: {100*other/tot:.1f}%')
print(f'named below: {100*listed/tot:.1f}%   spread too thin to list: {100*(tot-listed-bios-itcm-other)/tot:.1f}%')
for k,v in sorted(fn.items(),key=lambda kv:-kv[1])[:45]: print(f'{100*v/tot:5.1f}%  {k}')
if inc:
    print('\nOn the stack when sampled (callers; a function spanning several 128-byte pieces is counted once per piece, so read as a ranking):')
    for k,v in sorted(inc.items(),key=lambda kv:-kv[1])[:60]: print(f'{100*v/tot:5.1f}%  {k}')
PY
