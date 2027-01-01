IMG=$1; docker run -d --name probe --shm-size=1g $([ $CORE = none ] && echo --ulimit core=0) -v $PWD:/w -w /w $IMG sleep infinity
docker exec probe bash -c 'ulimit -c; cc -o /tmp/crash diag/crash.c $(pkg-config --cflags --libs webkitgtk-6.0)'
for i in 1 2 3; do docker exec -e WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1 -e GDK_BACKEND=x11 -e LIBGL_ALWAYS_SOFTWARE=1 probe xvfb-run -a /tmp/crash WebKitWebProcess 6 2>&1 | grep gone; done
for s in 1 2 3; do docker exec probe bash diag/loop.sh $s 1200 & done; wait
sudo coredumpctl list --no-pager | tail -40
