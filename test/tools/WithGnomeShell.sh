#!/usr/bin/env bash
# Runs a command as a Wayland client of a headless GNOME Shell of its own, which makes real input events on request
# (test/web/ShellPointer.hpp): WithGnomeShell.sh [--xwayland | --two-monitors] <command> [arguments...]. Status 77 where GNOME
# Shell is missing.
# With --two-monitors the shell has a second virtual monitor, at 120 Hz beside the one at 60 Hz.
# With --xwayland the command also has an X server of its own, drawn by the shell: unlike Xvfb, it presents the images of a GPU.
set -euo pipefail
xwayland=
if [[ ${1-} == --xwayland || (${1-} == --inside && ${2-} == --xwayland) ]]; then
    xwayland=Xwayland
fi
second=()
if [[ ${1-} == --two-monitors || (${1-} == --inside && ${2-} == --two-monitors) ]]; then
    second=(--virtual-monitor 1600x1000@120)
fi
for tool in gnome-shell gdbus dbus-run-session $xwayland; do
    if ! command -v "$tool" > /dev/null; then
        echo "skipped: $tool is not installed"
        exit 77
    fi
done
if [[ ${1-} != --inside ]]; then
    # A home of its own: the session reads and writes no setting of the user's.
    source "$(dirname "$0")/RemoveSessionHome.sh"
    home=$(mktemp -d)
    trap 'remove_session_home "$home"' EXIT
    mkdir -m 700 "$home/runtime"
    mkdir -p "$home/config/glib-2.0/settings"
    printf '%s\n' '[org/gnome/desktop/interface]' 'enable-hot-corners=false' 'enable-animations=false' \
        '[org/gnome/shell]' "welcome-dialog-last-shown-version='999'" > "$home/config/glib-2.0/settings/keyfile"
    # A terminal inside a snap gives the settings schemas of the snap, with which the shell of the system does not start.
    if [[ -n ${GSETTINGS_SCHEMA_DIR-} ]]; then
        export XDG_DATA_DIRS=/usr/local/share:/usr/share
    fi
    env -u DISPLAY -u WAYLAND_DISPLAY -u GSETTINGS_SCHEMA_DIR -u GIO_MODULE_DIR HOME="$home" XDG_RUNTIME_DIR="$home/runtime" XDG_CONFIG_HOME="$home/config" \
        XDG_DATA_HOME="$home/data" XDG_CACHE_HOME="$home/cache" GSETTINGS_BACKEND=keyfile \
        dbus-run-session -- "$0" --inside "$@"
    exit
fi
shift
if [[ -n $xwayland || ${#second[@]} -gt 0 ]]; then
    shift
fi
# The shell talks to the system bus at start-up. A container without one gets a private bus in its place: nothing answers
# on it, which the shell accepts.
if [[ ! -S /run/dbus/system_bus_socket ]]; then
    export DBUS_SYSTEM_BUS_ADDRESS="unix:path=$XDG_RUNTIME_DIR/system-bus"
    dbus-daemon --session --fork --address="$DBUS_SYSTEM_BUS_ADDRESS" --print-pid > "$XDG_RUNTIME_DIR/system-bus.pid"
    trap 'kill "$(cat "$XDG_RUNTIME_DIR/system-bus.pid")" 2>/dev/null || true' EXIT
fi
"$(command -v gnome-shell)" --headless --unsafe-mode --no-x11 --wayland-display=webfront-shell \
    --virtual-monitor 1920x1200@60 "${second[@]}" > "$XDG_RUNTIME_DIR/shell.log" 2>&1 &
shell=$!
xserver=
stop() {
    if [[ -n $xserver ]]; then
        kill "$xserver" 2>/dev/null || true
        wait "$xserver" 2>/dev/null || true
    fi
    kill "$shell" 2>/dev/null || true
    wait "$shell" 2>/dev/null || true
    if [[ -f $XDG_RUNTIME_DIR/system-bus.pid ]]; then
        kill "$(cat "$XDG_RUNTIME_DIR/system-bus.pid")" 2>/dev/null || true
    fi
}
trap stop EXIT
# The shell is ready once it answers, with its overview closed: it is open at start-up and takes the clicks.
ready=
for ((attempt = 0; attempt < 200; ++attempt)); do
    kill -0 "$shell" 2>/dev/null || break
    if [[ -S $XDG_RUNTIME_DIR/webfront-shell ]]; then
        state=$(gdbus call --session --dest org.gnome.Shell --object-path /org/gnome/Shell --method org.gnome.Shell.Eval \
            'Main.layoutManager._startingUp ? "starting" : (Main.overview.visible ? (Main.overview.hide(), "hiding") : "ready")' \
            2> /dev/null || true)
        case $state in
            *ready*)
                ready=yes
                break
                ;;
            "(false"*) break ;;
        esac
    fi
    sleep 0.1
done
if [[ -z $ready ]]; then
    echo "GNOME Shell did not come up: ${state-}" >&2
    tail -40 "$XDG_RUNTIME_DIR/shell.log" >&2
    exit 1
fi
if [[ -n $xwayland ]]; then
    WAYLAND_DISPLAY=webfront-shell Xwayland -displayfd 4 -geometry 1280x900 -nolisten tcp \
        4> "$XDG_RUNTIME_DIR/display" > "$XDG_RUNTIME_DIR/xwayland.log" 2>&1 &
    xserver=$!
    for ((attempt = 0; attempt < 100; ++attempt)); do
        [[ -s $XDG_RUNTIME_DIR/display ]] && break
        kill -0 "$xserver" 2>/dev/null || break
        sleep 0.1
    done
    if [[ ! -s $XDG_RUNTIME_DIR/display ]]; then
        echo "Xwayland did not come up" >&2
        tail -40 "$XDG_RUNTIME_DIR/xwayland.log" >&2
        exit 1
    fi
    DISPLAY=:$(< "$XDG_RUNTIME_DIR/display") XDG_SESSION_TYPE=wayland WAYLAND_DISPLAY=webfront-shell WEBFRONT_TEST_GNOME_SHELL=1 "$@"
    exit
fi
env -u DISPLAY WAYLAND_DISPLAY=webfront-shell GDK_BACKEND=wayland WEBFRONT_TEST_GNOME_SHELL=1 "$@"
