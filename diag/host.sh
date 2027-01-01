IMG=$1; docker run -d --name probe --shm-size=1g --cap-add SYS_PTRACE $([ $CORE = none ] && echo --ulimit core=0) -v $PWD:/w -w /w $IMG sleep infinity
docker exec probe bash -c 'ulimit -c; cc -o /tmp/crash diag/crash.c $(pkg-config --cflags --libs webkitgtk-6.0); (apt-get update && apt-get install -y gdb) >/dev/null 2>&1; gdb --version | head -1'
docker exec probe bash diag/watch.sh & w=$!
for s in 1 2 3; do docker exec probe bash diag/loop.sh $s 1800 & l="$l $!"; done
( while sleep 60; do echo "HOST $(date +%T) load $(cut -d' ' -f1-4 /proc/loadavg) free $(free -m | awk '/Mem/{print $7}') dumping $(pgrep -c systemd-coredum)"; done ) & h=$!
wait $l; kill $w $h; sudo coredumpctl list --no-pager | tail -40; sudo dmesg | tail -15
