# tour.sh <seconds> <mra>... : each game for a while, its report and the picture (/tmp/fb-<setname>.raw), back to Candy Cab
trap 'echo load_core /media/fat/menu.rbf > /dev/MiSTer_cmd' EXIT
t=$1; shift; c=mister_magik_launch
for f in "$@"; do
 rm -f /tmp/tate.stats; echo "$c /media/fat/_Arcade/$f" > /dev/MiSTer_cmd; c=load_core; sleep $t; n=$(cat /tmp/CORENAME)
 echo "== $n up $(cut -d' ' -f1 /proc/uptime) $(awk '{for(i=1;i<=NF;i++){if($i=="late")l+=$(i+1);if($i=="missed")m+=$(i+1);if($i=="frames")n+=$(i+1)}}END{print "frames",n,"late",l,"missed",m}' /tmp/tate.stats)"; head -2 /tmp/tate.stats; tail -2 /tmp/tate.stats
 dd if=/dev/fb0 of=/tmp/fb-$n.raw bs=245760 count=1 2>/dev/null
done
