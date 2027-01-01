trap 'echo load_core /media/fat/menu.rbf > /dev/MiSTer_cmd' EXIT
i=0; c=mister_magik_launch
while [ $i -lt ${1:-9} ]; do
 case $((i%3)) in 0) f="DoDonPachi (World, 1997 2-5 Master Ver.).mra"; n=ddonpach; t=110;; 1) f="Donkey Kong (US, Set 1).mra"; n=dkong; t=35;; 2) f="1943 The Battle of Midway (Euro).mra"; n=1943; t=75;; esac
 [ $i -ge 3 ] && t=28
 rm -f /tmp/tate.stats; echo "$c /media/fat/_Arcade/$f" > /dev/MiSTer_cmd; sleep $t
 echo "$i $(cat /tmp/CORENAME) up $(cut -d' ' -f1 /proc/uptime) $(awk '{for(i=1;i<=NF;i++){if($i=="late")l+=$(i+1);if($i=="missed")m+=$(i+1);if($i=="frames")n+=$(i+1)}}END{print "frames",n,"late",l,"missed",m}' /tmp/tate.stats)"; [ $i -lt 3 ] && tail -4 /tmp/tate.stats | cut -d, -f2,4-
 # every other time leave through the menu, as a player does
 if [ $((i%2)) = 1 ]; then echo load_core /media/fat/menu.rbf > /dev/MiSTer_cmd; sleep 12; echo "  menu: $(cat /tmp/CORENAME)"; c=mister_magik_launch; else c=load_core; fi
 i=$((i+1)); done
