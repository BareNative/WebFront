IMG=$1; docker run -d --name probe --shm-size=1g --cap-add SYS_PTRACE -v $PWD:/w -v /var/lib/systemd/coredump:/cores -w /w $IMG sleep infinity
docker exec probe bash -c 'cc -o /tmp/crash diag/crash.c $(pkg-config --cflags --libs webkitgtk-6.0); (apt-get update && apt-get install -y gdb) >/dev/null 2>&1; gdb --version | head -1'
for s in $(seq ${SERIES:-4}); do docker exec probe bash diag/loop.sh $s 780 & done; wait
coredumpctl list --no-pager; sudo ls -la /var/lib/systemd/coredump
k=0; for p in $(coredumpctl list --no-pager --no-legend | awk '{for(i=1;i<=NF;i++) if($i ~ /^[0-9]+$/){print $i; break}}' | tac | head -6); do
  k=$((k+1)); echo "######## core of $p"; coredumpctl info $p --no-pager | grep -E 'PID|Signal|Timestamp|Command|Storage'
  coredumpctl dump $p -o core.$k >/dev/null 2>&1; exe=$(coredumpctl info $p --no-pager | sed -n 's/^ *Executable: //p')
  docker exec -e DEBUGINFOD_URLS=https://debuginfod.ubuntu.com probe timeout 400 gdb -batch -iex 'set debuginfod enabled on' -ex 'bt 60' -ex 'thread apply all bt 30' $exe /w/core.$k 2>&1 | grep -vE '^Download|^\[New|^warning' | cut -c1-260 | head -260; rm -f core.$k
done
