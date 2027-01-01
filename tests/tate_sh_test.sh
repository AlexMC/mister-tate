#!/bin/sh
# tate_sh_test.sh <folder with MiSTer.ini, tate/games.txt, tate/tate.sh>: switching on and off on a copy
set -eu; export FAT=$1; I=$FAT/MiSTer.ini; S=$FAT/tate/tate.sh; ok() { echo "ok: $1"; }; n=$(grep -c ' flip=' $FAT/tate/games.txt); n=$((n-1))   # one is the comment
c() { grep -c "main=tate/MiSTer_tate" $I || true; }
sh $S off; [ "$(c)" = 0 ] && ! grep -qi "tate prototype\|MiSTer TATE" $I; cp $I $FAT/plain; ok "off leaves no trace"
sh $S on; [ "$(c)" = $n ]; ok "on: $n games"; cp $I $FAT/first
sh $S on; cmp $I $FAT/first; ok "on twice is the same"
sh $S off; cmp $I $FAT/plain; ok "off gives back the same file"
sh $S on 1943 dkong; [ "$(c)" = 2 ]; ok "only the games named"
printf '; >>> QuarterUp LinkSync (managed)\n[LSYNC*]\nmain=linksync/MiSTer_linksync\n; <<< QuarterUp LinkSync\n' > $FAT/ls
grep -v "LinkSync\|LSYNC\|linksync" $FAT/plain > $I; sh $S on; tail -1 $I | grep -q "<<< MiSTer TATE"; ok "without LinkSync it goes last"
cat $FAT/ls >> $I; sh $S off; sh $S on; [ "$(grep -n '^\[LSYNC' $I | cut -d: -f1)" -gt "$(grep -n '<<< MiSTer TATE' $I | cut -d: -f1)" ]; ok "LinkSync's section stays last"
echo "x" > $I; if sh $S on; then exit 1; fi; [ "$(cat $I)" = x ]; ok "a broken ini is not touched"
rm -f $FAT/plain $FAT/first $FAT/ls
echo "all ok"
