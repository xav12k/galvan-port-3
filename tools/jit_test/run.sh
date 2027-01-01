#!/bin/bash
# Builds the test code for Windows x86-64 and for this machine, runs it through the translator and compares.
# (Needs clang, lld, cargo; Linux on ARM64 or x86-64.)
set -e
export W64_AHEAD=0                                  # (its own part below)
cd "$(dirname "$0")"; W=${W:-/tmp/jit_test}; mkdir -p $W
clang -O2 -c ../../runtime/src/unaligned.c -o $W/unaligned.o; rm -f $W/libunaligned.a; ar rcs $W/libunaligned.a $W/unaligned.o
if [ -z "$HOOKS_ONLY" ]; then
for seed in ${SEEDS:-1 2 3}; do
  python3 gen.py $seed > $W/rnd$seed.cpp
  for o in O2 O1; do
    F="-$o -ffp-contract=off -fno-exceptions -fno-rtti -w -I. -fno-builtin"
    clang++ --target=x86_64-pc-windows-msvc $F -fno-threadsafe-statics -mno-stack-arg-probe -c test.cpp -o $W/a.obj
    clang++ --target=x86_64-pc-windows-msvc $F -mno-stack-arg-probe -c $W/rnd$seed.cpp -o $W/b.obj
    lld-link /nodefaultlib /entry:run_test /subsystem:console /base:0x140000000 /fixed /out:$W/t$seed$o.exe $W/a.obj $W/b.obj
  done
  clang++ -shared -fPIC -O1 -ffp-contract=off -fno-exceptions -fno-rtti -w -I. test.cpp $W/rnd$seed.cpp -o $W/ref$seed.so
done
( cd ../../jit; RUSTFLAGS="-L $W" cargo build --release --example jit_test )
T=$(ls ../../jit/target/release/examples/jit_test)
rm -rf $W/cache; mkdir -p $W/cache; timeout 300 $T $W/t1O2.exe $W/ref1.so $W/cache faults
for seed in ${SEEDS:-1 2 3}; do for o in O2 O1; do
  for opt in 0 1 2 4 8 15 18 31; do
    [ $seed$o = 1O2 ] || [ $opt = 31 ] || continue
    rm -rf $W/cache; mkdir -p $W/cache
    echo "== seed $seed $o SE64_JIT_OPT=$opt"
    SE64_JIT_OPT=$opt timeout 200 $T $W/t$seed$o.exe $W/ref$seed.so $W/cache
  done
  echo "== the same from the file"
  SE64_JIT_OPT=31 timeout 200 $T $W/t$seed$o.exe $W/ref$seed.so $W/cache | tail -2
  echo "== after an update: the file of an older version is there"
  f=$(ls $W/cache/wdjit-v2-*.bin); g=$(echo "$f" | sed 's/wdjit-v2-/wdjit-v1-/; s/-o[0-9]*-/-/')
  mv "$f" "$g"; printf '\1' | dd of="$g" bs=1 seek=8 conv=notrunc status=none
  SE64_JIT_OPT=31 timeout 200 $T $W/t$seed$o.exe $W/ref$seed.so $W/cache > $W/log 2>&1 || { cat $W/log; exit 1; }
  grep -E "again|WRONG|translated|right" $W/log; ls $W/cache; [ ! -e "$g" ]
done; done
echo "== ahead of time: all functions first, then the program takes them from the file"
export W64_AHEAD=1
for seed in ${SEEDS:-1 2 3}; do for o in O2 O1; do
  rm -rf $W/cache; mkdir -p $W/cache
  run() { SE64_JIT_OPT=31 timeout 300 $T $W/t$seed$o.exe $W/ref$seed.so $W/cache > $W/log 2>&1 || { cat $W/log; exit 1; }; grep -E "ahead|WRONG|translated|right" $W/log; }
  echo "-- $seed $o new"; run; grep -q "complete 1" $W/log
  f=$(ls $W/cache/ahead-*.bin); n=$(stat -c %s $f); [ ! -e $f.trying ]
  echo "-- interrupted: half of the file, and one function in work"; rm $W/cache/wdjit-*; truncate -s $((n / 2)) $f
  printf '\x00\x10\x00\x40\x01\x00\x00\x00' > $f.trying; truncate -s 128 $f.trying; run; grep -q "complete 1" $W/log
  echo "-- a damaged file: what is broken must be noticed"; rm $W/cache/wdjit-*
  python3 - $f <<'P'
import sys,random
b=bytearray(open(sys.argv[1],'rb').read()); random.seed(1)
for i in range(60): b[random.randrange(24,len(b)*9//10)]^=0x55
open(sys.argv[1],'wb').write(b)
P
  run
done; done
fi
echo "== code that changes while it runs (hooks); then again with the file of the first run"
clang++ --target=x86_64-pc-windows-msvc -O2 -fno-exceptions -fno-rtti -fno-builtin -fno-threadsafe-statics -mno-stack-arg-probe -c hook.cpp -o $W/h.obj
lld-link /nodefaultlib /entry:run_hook /subsystem:console /base:0x140000000 /fixed /out:$W/h.exe $W/h.obj
( cd ../../jit; RUSTFLAGS="-L $W" cargo build --release --example hook_test )
H=../../jit/target/release/examples/hook_test
for ahead in 0 1; do rm -rf $W/hc; mkdir -p $W/hc; for again in 1 2; do W64_AHEAD=$ahead SE64_JIT_OPT=31 timeout 120 $H $W/h.exe $W/hc 2> $W/log || { tail -20 $W/log; exit 1; }; done; done
