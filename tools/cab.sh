#!/bin/bash
# cab.sh run <cmd> | put <local> <remote> | get <remote> <local>  (one shared connection: the cab refuses quick repeated logins)
H=root@${CAB:-192.168.6.100}; export SSHPASS=1
O="-o ConnectTimeout=8 -o LogLevel=ERROR -o PubkeyAuthentication=no -o PreferredAuthentications=password -o ControlMaster=auto -o ControlPath=/tmp/cab-ssh-%r -o ControlPersist=600"
case $1 in
 run) shift; exec sshpass -e ssh $O $H "$@";;
 put) case "$3" in *MiSTer_tate) [ "$(sshpass -e ssh $O $H cat /tmp/CORENAME)" = MENU ] || { echo "refused: the cab may be running it"; exit 1; };; esac
  sshpass -e ssh $O $H "cat > '$3.new'" < "$2"; a=$(md5 -q "$2"); b=$(sshpass -e ssh $O $H "md5sum '$3.new' | cut -d' ' -f1"); [ "$a" = "$b" ] || { echo "copy failed $a $b"; exit 1; }; sshpass -e ssh $O $H "chmod +x '$3.new'; mv '$3.new' '$3'";;
 get) sshpass -e ssh $O $H "cat '$2'" > "$3";;
esac
