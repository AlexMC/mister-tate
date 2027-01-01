#!/bin/sh
# install.sh on <setname>... | off     (on the cab) adds or removes our block in MiSTer.ini
I=/media/fat/MiSTer.ini; T=/media/fat/tate/ini.new
[ -f /media/fat/tate/MiSTer.ini.before ] || cp $I /media/fat/tate/MiSTer.ini.before
sed '/^; >>> tate prototype/,/^; <<< tate prototype/d' $I > $T || exit 1
if [ "$1" = on ]; then shift; { echo "; >>> tate prototype (remove: sh /media/fat/tate/install.sh off)"; for g in "$@"; do printf '[%s]\nmain=tate/MiSTer_tate\n' "$g"; done; echo "; <<< tate prototype"; } >> $T; fi
[ -s $T ] && grep -q "^\[MiSTer\]" $T && cp $T $I && rm $T && sync && tail -14 $I
