export WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1 GDK_BACKEND=x11 GSK_RENDERER=cairo LIBGL_ALWAYS_SOFTWARE=1 HOME=/tmp/h$1; mkdir -p $HOME
end=$(( $(date +%s) + $2 )); n=0; slow=0
while [ $(date +%s) -lt $end ]; do for m in "return 0" "destroy 0"; do
  echo "$(date +%s) $n $m" > /tmp/beat$1; a=$(date +%s%N); xvfb-run -a /tmp/crash $m 2>&1 | cat >/tmp/o$1; d=$(( ($(date +%s%N)-a)/1000000 )); n=$((n+1))
  if [ $d -gt 5000 ]; then slow=$((slow+1)); echo "SLOW series $1 pass $n mode $m $d ms, ended $(date +%T)"; fi
  [ $((n % 200)) = 0 ] && echo "AT series $1 pass $n $(date +%T)"
done; done; echo "TOTAL series $1: $n passes, $slow slow"; echo "$(date +%s) done" > /tmp/beat$1; touch /tmp/end$1
