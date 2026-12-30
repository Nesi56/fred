#!/bin/sh
# Which processor features the engine may use. -march=native would be ideal, but some compilers and
# virtual machines get it wrong, so each feature must be both in this processor and known to the compiler.
cc=${CC:-cc}
out=
has() { grep -qm1 "^flags.*\\b$1\\b\|^Features.*\\b$1\\b" /proc/cpuinfo 2>/dev/null; }
try() { has "$1" && echo 'int main(void){return 0;}' | $cc "$2" -x c - -o /dev/null 2>/dev/null && out="$out $2"; }
case $(uname -m) in
  x86_64) try avx2 -mavx2; try fma -mfma; try f16c -mf16c; try avx_vnni -mavxvnni; try bmi2 -mbmi2 ;;
  aarch64) try asimddp -march=armv8.2-a+dotprod ;;
esac
echo "$out"
