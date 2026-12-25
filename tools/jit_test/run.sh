#!/bin/bash
# Builds the test code for Windows x86-64 and for this machine, runs it through the translator and compares.
# (Needs clang, lld, cargo; Linux on ARM64 or x86-64.)
set -e
cd "$(dirname "$0")"; W=${W:-/tmp/jit_test}; mkdir -p $W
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
clang -O2 -c ../../runtime/src/unaligned.c -o $W/unaligned.o; rm -f $W/libunaligned.a; ar rcs $W/libunaligned.a $W/unaligned.o
( cd ../../jit; RUSTFLAGS="-L $W" cargo build --release --example jit_test )
T=$(ls ../../jit/target/release/examples/jit_test)
rm -rf $W/cache; mkdir -p $W/cache; timeout 300 $T $W/t1O2.exe $W/ref1.so $W/cache faults
for seed in ${SEEDS:-1 2 3}; do for o in O2 O1; do
  for opt in 0 1 2 4 8 15 18 34 63; do
    [ $seed$o = 1O2 ] || [ $opt = 63 ] || continue
    rm -rf $W/cache; mkdir -p $W/cache
    echo "== seed $seed $o SE64_JIT_OPT=$opt"
    SE64_JIT_OPT=$opt timeout 200 $T $W/t$seed$o.exe $W/ref$seed.so $W/cache
  done
  echo "== the same from the file"
  SE64_JIT_OPT=63 timeout 200 $T $W/t$seed$o.exe $W/ref$seed.so $W/cache | tail -2
  echo "== after an update: the file of an older version is there"
  f=$(ls $W/cache/wdjit-v2-*.bin); g=$(echo "$f" | sed 's/wdjit-v2-/wdjit-v1-/; s/-o[0-9]*-/-/')
  mv "$f" "$g"; printf '\1' | dd of="$g" bs=1 seek=8 conv=notrunc status=none
  SE64_JIT_OPT=63 timeout 200 $T $W/t$seed$o.exe $W/ref$seed.so $W/cache > $W/log 2>&1 || { cat $W/log; exit 1; }
  grep -E "again|WRONG|translated|right" $W/log; ls $W/cache; [ ! -e "$g" ]
done; done
