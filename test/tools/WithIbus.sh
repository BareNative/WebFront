#!/usr/bin/env bash
# Runs a command on an X server of its own with an IBus of its own, so that keys go through a real input method and never through
# the user's: WithIbus.sh <engine> <command> [arguments...]. Status 77 where IBus or that engine is missing.
set -euo pipefail
if [[ ${1-} != --inside ]]; then
    for tool in ibus-daemon ibus xvfb-run dbus-run-session setxkbmap pgrep; do
        if ! command -v "$tool" > /dev/null; then
            echo "skipped: $tool is not installed"
            exit 77
        fi
    done
    # A home of its own: the session reads and writes no setting of the user's.
    source "$(dirname "$0")/RemoveSessionHome.sh"
    home=$(mktemp -d)
    trap 'remove_session_home "$home"' EXIT
    mkdir -m 700 "$home/runtime"
    env -u WAYLAND_DISPLAY XDG_SESSION_TYPE=x11 HOME="$home" XDG_RUNTIME_DIR="$home/runtime" XDG_CONFIG_HOME="$home/config" \
        XDG_DATA_HOME="$home/data" XDG_CACHE_HOME="$home/cache" GSETTINGS_BACKEND=memory \
        xvfb-run -a -s "-screen 0 1280x1400x24" dbus-run-session -- "$0" --inside "$@"
    exit
fi
engine=$2
shift 2
# A UTF-8 locale that every system has: the X library speaks to the input method in the encoding of the locale.
export XMODIFIERS=@im=ibus LC_ALL=C.UTF-8 WEBFRONT_TEST_PRIVATE_DISPLAY=1
ibus-daemon --xim > "$HOME/ibus.log" 2>&1 &
daemon=$!
stop() {
    kill "$daemon" 2> /dev/null || true
    wait "$daemon" 2> /dev/null || true
}
trap stop EXIT
for ((attempt = 0; attempt < 100; ++attempt)); do
    [[ -n $(ibus list-engine --name-only 2> /dev/null) ]] && break
    kill -0 "$daemon" 2> /dev/null || break
    sleep 0.1
done
if ! ibus list-engine --name-only 2> /dev/null | grep -Fx -- "$engine" > /dev/null; then
    echo "skipped: IBus has no engine $engine"
    exit 77
fi
# The panel chooses an engine of its own while it starts, which cancels a choice made meanwhile or replaces it.
for ((attempt = 0, kept = 0; attempt < 100 && kept < 5; ++attempt)); do
    if [[ $(ibus engine 2> /dev/null) == "$engine" ]]; then
        ((kept += 1))
    else
        kept=0
        ibus engine "$engine" 2> /dev/null || true
    fi
    sleep 0.1
done
if ((kept < 5)); then
    cat "$HOME/ibus.log" >&2
    exit 1
fi
# The panel is the process that draws the candidates. Without it the keys still compose, and only the candidates are missing: a command that
# fails is told apart from a panel that went away (#1253).
panel() {
    pgrep -P "$daemon" -f ibus-ui-gtk3 > /dev/null
}
for ((attempt = 0; attempt < 100; ++attempt)); do
    panel && break
    sleep 0.1
done
if ! panel; then
    echo "the panel of IBus is not running before the command: no candidate can be shown" >&2
    cat "$HOME/ibus.log" >&2
    exit 1
fi
status=0
"$@" || status=$?
if ((status != 0 && status != 77)); then
    if panel; then echo "the panel of IBus still runs"; else echo "the panel of IBus went away during the command: no candidate could be shown"; fi >&2
    echo "--- the log of IBus" >&2
    cat "$HOME/ibus.log" >&2
fi
exit "$status"
