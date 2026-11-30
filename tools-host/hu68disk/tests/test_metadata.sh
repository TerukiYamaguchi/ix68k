#!/bin/sh
# 項目の日時・属性・名前を決まった値で作れること、作ったものを読み戻して確かめられること
# （Issue #4）。
#   - copy / mkdir --time は FAT の日時の欄にそのまま書き、TZ に依らない
#   - list -l / --json で日時（生の値と読める形）・属性・最初のクラスタ・長さを出す
#   - attr で r h s a を立てる・落とす。d / v は変えられない
#   - mkfs --type 2hd --label でボリュームラベルを書く
#   - copy は小文字の名前に警告を出し、--upper で大文字に変える
set -eu

bin=$1
tmp=$(mktemp -d "${TMPDIR:-/tmp}/hu68disk-meta.XXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

stamp="2026-11-30 12:34:56"
# 日付 = (2026-1980)<<9 | 11<<5 | 30 = 0x5D7E、時刻 = 12<<11 | 34<<5 | 56/2 = 0x645C
date_raw=23934
time_raw=25692

printf 'hello\n' > "$tmp/a.dat"
printf 'world\n' > "$tmp/b.txt"

# ---- --time は TZ に依らず同じイメージになる ----
build() {
  TZ=$1 "$bin" mkfs "$2" --label TESTDISK --force > /dev/null
  TZ=$1 "$bin" copy "$2" --time "$stamp" "$tmp/a.dat" /A.DAT > /dev/null
  TZ=$1 "$bin" mkdir "$2" --time "$stamp" /SUB > /dev/null
  TZ=$1 "$bin" copy "$2" --time "$stamp" "$tmp/b.txt" /SUB/B.TXT > /dev/null
}
build UTC "$tmp/utc.xdf"
build Asia/Tokyo "$tmp/jst.xdf"
build America/New_York "$tmp/nyc.xdf"
cmp -s "$tmp/utc.xdf" "$tmp/jst.xdf" || fail "TZ=Asia/Tokyo でイメージが変わった"
cmp -s "$tmp/utc.xdf" "$tmp/nyc.xdf" || fail "TZ=America/New_York でイメージが変わった"
img=$tmp/utc.xdf

# ---- list -l ----
long=$("$bin" list "$img" -l)
echo "$long" | grep -q "A-----  0x20  $stamp  0x5D7E  0x645C        2           6  A.DAT" ||
  fail "list -l の A.DAT の行が違う: $long"
echo "$long" | grep -q -- "-D----  0x10  $stamp  0x5D7E  0x645C" || fail "list -l の SUB の行が違う"
echo "$long" | grep -q -- "--V---  0x08  -" || fail "list -l にボリュームラベルが無い"
echo "$long" | grep -q "TESTDISK$" || fail "2HD のラベルが TESTDISK でない"

# ---- list --json（機械で読み戻す） ----
"$bin" list "$img" --json > "$tmp/root.json"
"$bin" list "$img" --json /SUB > "$tmp/sub.json"
if command -v python3 > /dev/null 2>&1; then
  python3 -I - "$tmp/root.json" "$tmp/sub.json" "$date_raw" "$time_raw" "$stamp" << 'EOF'
import json, sys
root = json.load(open(sys.argv[1], encoding="utf-8"))
sub = json.load(open(sys.argv[2], encoding="utf-8"))
date_raw, time_raw, stamp = int(sys.argv[3]), int(sys.argv[4]), sys.argv[5]
by = {e["name"]: e for e in root["entries"]}
assert root["fat_bits"] == 12, root
a = by["A.DAT"]
assert (a["attr"], a["date"], a["time"], a["datetime"]) == (0x20, date_raw, time_raw, stamp), a
assert (a["cluster"], a["size"], a["name_sjis"]) == (2, 6, "412E444154"), a
assert by["SUB"]["attr"] == 0x10 and by["SUB"]["datetime"] == stamp, by["SUB"]
v = by["TESTDISK"]
assert v["attr"] == 0x08 and v["datetime"] is None, v
assert [e["name"] for e in sub["entries"]] == ["B.TXT"], sub
EOF
else
  grep -q "\"name\": \"A.DAT\", \"name_sjis\": \"412E444154\", \"attr\": 32, \"attr_text\": \"A-----\", \"date\": $date_raw, \"time\": $time_raw, \"datetime\": \"$stamp\", \"cluster\": 2, \"size\": 6" \
    "$tmp/root.json" || fail "list --json の A.DAT が違う"
fi

# ---- 日時の不正な指定は拒否する ----
for bad in "2026-11-30 12:34:57" "2026-02-29 00:00:00" "1979-12-31 00:00:00" \
  "2026-11-30T12:34:56" "2026-11-30 24:00:00" "2026-1-30 12:34:56"; do
  if "$bin" copy "$img" --time "$bad" "$tmp/a.dat" /X.DAT 2> /dev/null; then
    fail "--time '$bad' を受け付けた"
  fi
done
"$bin" copy "$img" --time "2024-02-29 23:59:58" "$tmp/a.dat" /LEAP.DAT > /dev/null ||
  fail "閏日を拒否した"

# ---- copyall は日時の欄を TZ に依らずそのまま引き継ぐ ----
TZ=UTC "$bin" mkfs "$tmp/dst.hds" --type scsi --force > /dev/null
TZ=Asia/Tokyo "$bin" copyall "$img" / "$tmp/dst.hds" / > /dev/null
"$bin" list "$tmp/dst.hds" -l /SUB | grep -q "A-----  0x20  $stamp  0x5D7E  0x645C" ||
  fail "copyall で日時が変わった"

# ---- attr ----
"$bin" attr "$img" /A.DAT +hs +r -a | grep -q "attr: /A.DAT ---SHR (0x07)" || fail "attr +hsr -a"
"$bin" list "$img" -l | grep -q -- "---SHR  0x07  $stamp" || fail "attr の結果が list -l に出ない"
"$bin" attr "$img" /A.DAT -r | grep -q "(0x06)" || fail "attr -r"
"$bin" attr "$img" /A.DAT | grep -q "(0x06)" || fail "attr の表示だけ"
"$bin" attr "$img" /SUB +h | grep -q -- "-D--H- (0x12)" || fail "ディレクトリの attr +h"
for bad in +d -v +x "+r -r" ++; do
  # shellcheck disable=SC2086 # "+r -r" は 2 つの引数として渡す
  if "$bin" attr "$img" /A.DAT $bad 2> /dev/null; then
    fail "attr $bad を受け付けた"
  fi
done
"$bin" list "$img" -l | grep -q "0x06  $stamp" || fail "拒否した attr でイメージが変わった"

# ---- 小文字の名前 ----
"$bin" copy "$img" "$tmp/a.dat" /low.dat 2> "$tmp/warn.txt" > /dev/null
grep -q "warning: 名前 'low.dat' に小文字が含まれます" "$tmp/warn.txt" || fail "小文字の警告が出ない"
LC_ALL=C grep -q 'low     dat' "$img" || fail "小文字の名前がそのまま書かれていない"
cp "$tmp/b.txt" "$tmp/mixCase.bin"
"$bin" copy "$img" --upper "$tmp/mixCase.bin" / 2> "$tmp/warn.txt" > /dev/null
test ! -s "$tmp/warn.txt" || fail "--upper で警告が出た"
LC_ALL=C grep -q 'MIXCASE BIN' "$img" || fail "--upper で大文字にならない"
if LC_ALL=C grep -qi 'mixCase bin' "$img" && ! LC_ALL=C grep -q 'MIXCASE BIN' "$img"; then
  fail "--upper の名前に小文字が残った"
fi
"$bin" copy "$img" "$tmp/a.dat" /UP.DAT 2> "$tmp/warn.txt" > /dev/null
test ! -s "$tmp/warn.txt" || fail "大文字の名前で警告が出た"

"$bin" fsck "$img" | grep -q '0 problem(s) found' || fail "fsck"
"$bin" fsck "$tmp/dst.hds" | grep -q '0 problem(s) found' || fail "fsck (copyall 先)"
echo "test_metadata: ok"
