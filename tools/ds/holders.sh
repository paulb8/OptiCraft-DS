#!/bin/sh
# What holds the heap, summed by function, from the last complete "holders"
# dump in the last run's debug.log (a build made with ALLOC_TRACE=<bytes>; the
# game writes a dump every 1200 frames, the first at frame 900).
#   tools/ds/holders.sh [N=60]         the N largest, by the code that allocated
#   BY=parent tools/ds/holders.sh      by that code's caller instead
#   DSRUN=.dsrun-private tools/ds/holders.sh   for a private.sh run
W="$(cd "$(dirname "$0")/../.." && pwd)"
R="${DSRUN:-$W/.dsrun}"
"$W/tools/ds/log.sh" > "$R/debug.log"
python3 - "$W" "$R" "${1:-60}" "${BY:-caller}" <<'PY'
import re,subprocess,sys,collections
W,R,n,by=sys.argv[1],sys.argv[2],int(sys.argv[3]),sys.argv[4]
lines=open(R+'/debug.log',errors='replace').read().split('\n')
ends=[i for i,l in enumerate(lines) if 'holders end' in l]
if not ends: sys.exit('no complete holders dump in the log')
end=ends[-1]; start=max(i for i,l in enumerate(lines[:end]) if 'holders:' in l)
print(lines[start][lines[start].index('holders:'):])
rows=[re.search(r'held (\d+) bytes in (\d+) blocks by ([0-9a-f]+),([0-9a-f]+)',l) for l in lines[start:end]]
rows=[(int(m.group(1)),int(m.group(2)),m.group(3),m.group(4)) for m in rows if m]
addrs=sorted({a for r in rows for a in r[2:] if a not in('0','1')})
out=subprocess.run(['/opt/devkitpro/devkitARM/bin/arm-none-eabi-addr2line','-C','-f','-e',W+'/src/dsi/build/OptiCraftDS.elf']+[hex(int(a,16)-1) for a in addrs],capture_output=True,text=True).stdout.split('\n')
def short(s):
    s=re.sub(r'std::__cxx11::basic_string<char, std::char_traits<char>, std::allocator<char> >','string',s)
    return re.sub(r'\(.*','',s)[:90]
names={a:short(out[2*i]) for i,a in enumerate(addrs)}; names['0']='?'; names['1']='(any)'
tot=collections.Counter(); cnt=collections.Counter()
for b,c,a,pa in rows:
    k=names[a] if by=='caller' else names[a]+'  <  '+names[pa]
    tot[k]+=b; cnt[k]+=c
print(f'listed: {sum(tot.values())/1024:.0f} KB')
for k,v in tot.most_common(n): print(f'{v/1024:7.1f}K {cnt[k]:6d}  {k}')
PY
