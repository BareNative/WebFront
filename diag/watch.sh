# in the container: a closing that lasts more than 100 s is described once, then killed
while :; do sleep 10; for s in 1 2 3; do [ -e /tmp/end$s ] && continue; read t n m < /tmp/beat$s 2>/dev/null || continue
  if [ $(( $(date +%s) - t )) -gt 100 ] && [ ! -e /tmp/seen$s.$n ]; then touch /tmp/seen$s.$n
    echo "HUNG series $s pass $n $m at $(date +%T)"; ps -eo pid,ppid,pgid,stat,etimes,wchan:24,args --forest | cut -c1-200
    for p in $(ps -eo pid=,etimes=,comm= | awk '$2>90 && $3 !~ /bash|sleep|cat|xvfb-run|ps/{print $1}'); do echo "---- $p $(tr '\0' ' ' </proc/$p/cmdline)"; timeout 60 gdb -p $p -batch -ex 'thread apply all bt 22' 2>/dev/null | grep -E '^(Thread|#)' | cut -c1-190 | head -150; done
    for p in $(ps -eo pid=,etimes=,comm= | awk '$2>90 && $3 ~ /^(crash|WebKit|Xvfb|xvfb-run|cat)/{print $1}'); do kill -9 $p; done
  fi; done; done
