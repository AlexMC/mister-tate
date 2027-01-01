# one.sh "<mra>" ["ctl"]: start a game and leave it running
rm -f /tmp/tate.stats; if [ "$(cat /tmp/CORENAME)" = MENU ]; then c=mister_magik_launch; else c=load_core; fi
echo "$c /media/fat/_Arcade/$1" > /dev/MiSTer_cmd
i=0; while [ $i -lt 40 ]; do sleep 1; i=$((i+1)); grep -q "fb 1" /tmp/tate.stats 2>/dev/null && break; done
[ -n "$2" ] && echo "$2" > /tmp/tate.ctl; sleep 4; cat /tmp/CORENAME; echo; tail -1 /tmp/tate.stats; uptime
