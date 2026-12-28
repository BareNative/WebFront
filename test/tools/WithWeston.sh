#!/usr/bin/env bash
# Runs a command as a Wayland client of a headless weston of its own: WithWeston.sh <weston> <command> [arguments...]
set -euo pipefail
weston=$1
shift
source "$(dirname "$0")/RemoveSessionHome.sh"
runtime=$(mktemp -d)  # mode 700, as Wayland requires
compositor=
cleanup() {
    if [[ -n $compositor ]]; then
        kill "$compositor" 2>/dev/null || true
        wait "$compositor" 2>/dev/null || true
    fi
    remove_session_home "$runtime"
}
trap cleanup EXIT
export XDG_RUNTIME_DIR=$runtime
"$weston" --backend=headless --socket=webfront-test --idle-time=0 >"$runtime/weston.log" 2>&1 &
compositor=$!
for ((attempt = 0; attempt < 100; ++attempt)); do
    [[ -S $runtime/webfront-test ]] && break
    kill -0 "$compositor" 2>/dev/null || break
    sleep 0.1
done
if [[ ! -S $runtime/webfront-test ]]; then
    cat "$runtime/weston.log" >&2
    exit 1
fi
env -u DISPLAY WAYLAND_DISPLAY=webfront-test GDK_BACKEND=wayland "$@"
