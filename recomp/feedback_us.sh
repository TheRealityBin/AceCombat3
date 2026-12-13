#!/bin/sh
# fold runtime misses (build_us/missing_funcs.txt) back into USA discovery and rebuild
set -e
cd "$(dirname "$0")"
M=../build_us/missing_funcs.txt
S1=$(stat -c %s ../bpb/usa/001.bin); S2=$(stat -c %s ../bpb/usa/002.bin)
E1=$(printf "%x" $((0x800ca908+S1))); E2=$(printf "%x" $((0x800ca908+S2)))
awk '$1<"800ae9f0"{print $1}' $M >> us_extra_roots.txt
awk -v e="$E1" '$1>="800ca908" && $1<e {print $1}' $M >> uso1_extra.txt
awk -v e="$E2" '$1>="800ca908" && $1<e {print $1}' $M >> uso2_extra.txt
for f in us_extra_roots uso1_extra uso2_extra; do sort -u -o $f.txt $f.txt; done
python3 -I discover.py ../fs/usa/ACE_MAIN.EXE 80025000 800ae9f0 us_funcs.json us_extra_roots.txt && python3 -I recompile.py us_funcs.json ../build_us/gen us >/dev/null
python3 -I discover.py ../bpb/usa/001.bin@800ca908 800ca908 $E1 uso1_funcs.json uso1_extra.txt && python3 -I recompile.py uso1_funcs.json ../build_us/gen uso1 >/dev/null
python3 -I discover.py ../bpb/usa/002.bin@800ca908 800ca908 $E2 uso2_funcs.json uso2_extra.txt && python3 -I recompile.py uso2_funcs.json ../build_us/gen uso2 >/dev/null
cd ../build_us && make -j2 2>&1 | grep " error" || true
rm -f $M
