src=$1 out=$2; shift 2; Z="python ../zigpy/ziglang/__main__.py"
$Z cc -target arm-linux-musleabi -mcpu=cortex_a9 -mfloat-abi=softfp -Os -w -fPIE -fno-stack-protector -fno-sanitize=all -Iinc $DEF -c $src.c -o $out.o &&
$Z ld.lld -pie -m armelf_linux_eabi --allow-shlib-undefined --hash-style=sysv --dynamic-linker=/system/bin/linker -z notext -o $out $out.o -Llib "$@" -lc -ldl $RT
