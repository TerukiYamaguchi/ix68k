#!/bin/sh
# 再現可能な Human68k / NetBSD の対話テスト用起動構成。
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"
usage() {
    echo "Usage: $0 {xvi-fd|060-hd|netbsd-060} [--prepare]" >&2
    exit 2
}
[ "$#" -ge 1 ] && [ "$#" -le 2 ] || usage
mode=$1
prepare=0
if [ "$#" -eq 2 ]; then
    [ "$2" = --prepare ] || usage
    prepare=1
fi
case "$mode" in
    xvi-fd) rom=rom/IPLROMXV.DAT; disk=disk/HUMAN302.XDF; boot=2HD0 ;;
    060-hd) rom=rom/IPLROM16.DAT; disk=disk/SYSTEM_HD.HDS; boot=SCSI0 ;;
    netbsd-060) rom=rom/IPLROM16.DAT; disk=disk/netbsd-11.1/NetBSD-11.1-x68k.HDS; boot=SCSI0 ;;
    *) usage ;;
esac
cgrom=rom/CGROM_XEiJ.DAT
seed=disk/netbsd-11.1/sram.dat
for file in "$rom" "$cgrom" "$disk" "$seed"; do
    if [ ! -r "$file" ]; then
        echo "必要なファイルを読めません: $root/$file" >&2
        exit 1
    fi
done
build_dir=${IX68K_TEST_BUILD_DIR:-/tmp/ix68k-test-gui}
cmake -S . -B "$build_dir" -DPLATFORM_NULL=OFF -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build "$build_dir" --target ix68k sram_switch --parallel 4
run_dir=$(mktemp -d "${TMPDIR:-/tmp}/ix68k-${mode}.XXXXXXXX")
# macOS の clonefile は原本を変更しない。対応しない場合は通常コピー。
copy_image() {
    if ! cp -c "$1" "$2" 2>/dev/null; then
        cp "$1" "$2"
    fi
}
copy_image "$disk" "$run_dir/disk.$([ "$mode" = xvi-fd ] && echo XDF || echo HDS)"
copy_image "$seed" "$run_dir/sram.dat"
"$build_dir/sram_switch" -f "$run_dir/sram.dat" M=12288 "B=$boot"
{
    printf 'rom = %s/%s\n' "$root" "$rom"
    printf 'cgrom = %s/%s\n' "$root" "$cgrom"
    printf 'sram = %s/sram.dat\n' "$run_dir"
    printf 'keyboard_layout = us\n'
    case "$mode" in
        xvi-*) printf 'series = xvi\ncpu_model = 68000\ncpu_clock = 16\n' ;;
        *) printf 'series = x68030\naccelerator = 060turbo\ncpu_model = 68060\ncpu_clock = 50\nfpu = on\nlocal_memory = 128\n' ;;
    esac
    if [ "$mode" = xvi-fd ]; then
        printf 'fd0 = %s/disk.XDF\n' "$run_dir"
    else
        printf 'scsi_disk0 = %s/disk.HDS\n' "$run_dir"
        case "$mode" in
            *-hd) printf 'scsi_disk1 = MODRV\nscsi_disk2 = CD\n' ;;
        esac
    fi
} > "$run_dir/ix68k.cfg"
printf '作業ディレクトリ: %s\n設定: %s/ix68k.cfg\n' "$run_dir" "$run_dir"
if [ "$prepare" -eq 1 ]; then
    exit 0
fi
exec "$build_dir/ix68k" -config "$run_dir/ix68k.cfg"
