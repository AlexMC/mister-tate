# scan.sh: starts every game of /media/fat/tate/scan/list (number|setname|mra), notes its numbers and keeps three
# pictures of each. Stops when somebody else starts something, or when /tmp/scan.stop exists. Continues where it was.
D=/media/fat/tate/scan; cd $D || exit 1; touch log; c=load_core; [ "$(cat /tmp/CORENAME)" = MENU ] && c=mister_magik_launch
while IFS='|' read -r i s f; do
  grep -q "^$i|" log && continue
  [ -f /tmp/scan.stop ] && { echo "stopped on request"; break; }
  rm -f /tmp/tate.stats; echo "$c /media/fat/_Arcade/$f" > /dev/MiSTer_cmd; c=load_core; t=0
  while [ $t -lt 45 ]; do sleep 1; t=$((t+1)); grep -q "^$s .*fb [1-9]" /tmp/tate.stats 2>/dev/null && break; done
  ok=1; [ $t -ge 45 ] && ok=0
  for k in 1 2 3; do sleep $((k*2+2)); dd if=/dev/fb0 bs=245760 count=1 2>/dev/null | gzip -1 > $i-$k.gz; done
  n=$(cat /tmp/CORENAME); p=$(ps w | grep "/media/fat/_Arcade/" | grep -v grep | head -1 | sed 's/.*cores\///;s/ .*//')
  echo "$i|$s|$ok|$t|$n|$p|$(tail -1 /tmp/tate.stats 2>/dev/null)" >> log
  [ "$(echo $n | tr A-Z a-z)" = "$(echo $s | tr A-Z a-z)" ] || { echo "$i $s: $n is running"; [ "$n" = MENU ] && c=mister_magik_launch; }
  ps w | grep -F "/media/fat/_Arcade/$f" | grep -qv grep || { echo "$i $s: something else was started"; exit 0; }
done < list
echo load_core /media/fat/menu.rbf > /dev/MiSTer_cmd; echo "end"
