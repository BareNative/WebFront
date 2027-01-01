cat /proc/sys/kernel/core_pattern /proc/sys/kernel/core_pipe_limit; ulimit -c; nproc
cc -o /tmp/crash diag/crash.c $(pkg-config --cflags --libs webkitgtk-6.0)
export WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1 GDK_BACKEND=x11 GSK_RENDERER=cairo LIBGL_ALWAYS_SOFTWARE=1
for i in 1 2 3; do for who in WebKitNetworkProcess WebKitWebProcess self; do for s in 9 6 11; do
  a=$(date +%s%N); xvfb-run -a /tmp/crash $who $s 2>&1 | grep -vE 'MESA|^$|dbus'; echo "== $who signal $s: whole run $(( ($(date +%s%N)-a)/1000000 )) ms"
done; done; done
