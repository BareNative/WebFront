# Sourced by the scripts that run a test in a session of its own (WithGnomeShell.sh, WithIbus.sh, WithWeston.sh).
# remove_session_home <directory>, for a trap on EXIT: a service of the session or a process of the engine may still write there for a
# moment, and rm then fails. The status of the script stays that of the test; what cannot be removed in two seconds is said, and left.
remove_session_home() {
    local attempt
    for ((attempt = 0; attempt < 20; ++attempt)); do
        rm -rf "$1" 2> /dev/null && return 0
        sleep 0.1
    done
    rm -rf "$1" || echo "left behind: $1 is still written by a process of the session" >&2
    return 0
}
