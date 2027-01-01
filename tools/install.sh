#!/bin/sh
# install.sh on <setname>... | off     (on the cab) adds or removes our block in MiSTer.ini
I=/media/fat/MiSTer.ini; T=/media/fat/tate/ini.new
[ -f /media/fat/tate/MiSTer.ini.before ] || cp $I /media/fat/tate/MiSTer.ini.before
sed '/^; >>> tate prototype/,/^; <<< tate prototype/d' $I > $T || exit 1
if [ "$1" = on ]; then
  shift; B=/media/fat/tate/ini.block
  { echo "; >>> tate prototype (remove: sh /media/fat/tate/install.sh off)"; for g in "$@"; do printf '[%s]\nmain=tate/MiSTer_tate\n' "$g"; done; echo "; <<< tate prototype"; } > $B
  # The last matching section wins. Online copies share the setname of the normal game, so LinkSync's section must come after ours.
  awk -v B=$B 'function put(l) { while ((getline l < B) > 0) print l; done = 1 } /^; >>> QuarterUp LinkSync/ && !done { put() } { print } END { if (!done) put() }' $T > $T.2 && mv $T.2 $T; rm $B
fi
[ -s $T ] && grep -q "^\[MiSTer\]" $T && cp $T $I && rm $T && sync && tail -14 $I
