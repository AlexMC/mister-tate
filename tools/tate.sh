#!/bin/sh
# tate.sh on | off     vertical games upright, or as their cores send them
# tate.sh on <setname>...   only these
# Adds or removes one marked block in MiSTer.ini that starts our Main for the games in games.txt.
F=${FAT:-/media/fat}; D=$F/tate; I=$F/MiSTer.ini; T=$D/ini.new
case "$1" in on|off) ;; *) echo "usage: tate.sh on|off"; exit 2;; esac
set -e
[ -f $D/MiSTer.ini.before ] || cp $I $D/MiSTer.ini.before
# the second pattern is the block of the prototype
sed -e '/^; >>> MiSTer TATE/,/^; <<< MiSTer TATE/d' -e '/^; >>> tate prototype/,/^; <<< tate prototype/d' $I > $T
grep -qi '^\[mister\]' $T || { rm $T; echo "no [MiSTer] section in $I: left as it is"; exit 1; }
if [ "$1" = on ]; then
  shift
  [ $# -gt 0 ] || set -- $(awk '/^#/ || /^core:/ || / on=0/ { next } NF { print $1 }' $D/games.txt)
  { echo "; >>> MiSTer TATE (remove: sh $D/tate.sh off)"; for g in "$@"; do printf '[%s]\nmain=tate/MiSTer_tate\n' "$g"; done; echo "; <<< MiSTer TATE"; } > $D/ini.block
  # The last matching section wins. Online copies share the setname of the normal game, so LinkSync's section must come after ours.
  awk -v B=$D/ini.block 'function put(l) { while ((getline l < B) > 0) print l; done = 1 } /^; >>> QuarterUp LinkSync/ && !done { put() } { print } END { if (!done) put() }' $T > $T.2
  mv $T.2 $T; rm $D/ini.block
fi
cp $T $I.tate-new && mv $I.tate-new $I && rm $T && sync
