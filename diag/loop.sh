# in the container: $1 series, $2 seconds
export WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1 GDK_BACKEND=x11 GSK_RENDERER=cairo LIBGL_ALWAYS_SOFTWARE=1 HOME=/tmp/h$1; mkdir -p $HOME
end=$(( $(date +%s) + $2 )); n=0
while [ $(date +%s) -lt $end ]; do for m in "return 0" "destroy 0"; do
  a=$(date +%s%N); echo "$(date +%T.%N) series $1 $m" >>/tmp/modes; xvfb-run -a /tmp/crash $m >/tmp/o$1 2>&1; s=$?; d=$(( ($(date +%s%N)-a)/1000000 )); n=$((n+1))
  if [ $d -gt 5000 ] || [ $s != 0 ]; then echo "SLOW series $1 pass $n mode $m status $s $d ms, ended $(date +%T)"; grep -vE 'MESA|dbus|^$' /tmp/o$1; fi
done; done; echo "TOTAL series $1: $n passes"
