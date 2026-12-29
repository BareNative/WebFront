#!/bin/bash
# Runs on this Mac the macOS jobs of "Build and Test" that GitHub gives no runner to (.github/CONTRIBUTING.md, "A local Mac").
# launchd starts it every minute (install.sh). It ends at once when nothing waits; otherwise it serves the jobs one after the
# other and keeps the Mac awake meanwhile. A job that cannot be served yet only keeps it awake on mains power.
# Written for the bash 3.2 of macOS. Needs gh, logged in with admin rights on the repository.
#
# The Mac serves its owner only: the pull requests they opened, whose last push and whose every commit are theirs, then what they
# pushed or merged into develop, while it is its last commit. Who reviews or merges a pull request does not matter. The
# repository is public, so no runner stays registered: one is made for one job, under a label nobody can guess, and refuses on
# arrival any job of another run.
set -uo pipefail

repo="${WEBFRONT_RUNNER_REPO:?the repository, owner/name}"
owner="${WEBFRONT_RUNNER_OWNER:?the GitHub login of the owner of this Mac}"
delay="${WEBFRONT_RUNNER_DELAY:-180}"           # seconds a job may wait for a hosted runner
workflow="BuildAndTest.yml"
variable="WEBFRONT_MACOS_RUNNER"                # read by runs-on in the workflow: {"<run id>": "<label>"}
prefix="webfront-macos-"
here="$(cd "$(dirname "$0")" && pwd)"
state="$here/state"                             # the run being served: "<run id> <runner id> <process group>"
skipped="$here/skipped"                         # "<run id>/<attempt>" not to look at again: not the owner's, not abandoned, or an old workflow
api="repos/$repo/actions"
mkdir -p "$here"

# One instance at a time, also when it is started by hand. The lock of a process that is gone does not count.
/usr/bin/shlock -f "$here/lock" -p $$ || exit 0

# The Mac may serve other repositories too: each watcher holds this lock while, and only while, one of its jobs runs here,
# so that one job runs at a time and a watcher that merely waits holds nobody off.
machine="$HOME/.macos-runner.lock"
borrowed=""
borrow() {
    /usr/bin/shlock -f "$machine" -p $$ || return 1
    borrowed=1
}
release() { [ -n "$borrowed" ] && rm -f "$machine"; borrowed=""; }

trap 'rm -f "$here/lock"' EXIT
[ "$(stat -f %z "$here/serve.log" 2>/dev/null || echo 0)" -gt 1000000 ] && : >"$here/serve.log"

log() { echo "$(date '+%Y-%m-%d %H:%M:%S') $*"; }

on_mains() { grep -q "'AC Power'" <<<"$(pmset -g batt)"; }

# Whether this session shows the windows it is given, which the desktop jobs need: behind the lock screen, or under a full screen
# application, WebKit suspends the pages and their tests only time out. A display that sleeps is woken first.
shows_windows() {
    ioreg -n Root -d1 | grep -q '"IOConsoleLocked" = Yes' && return 1
    caffeinate -u -t 5 &
    [ "$(osascript -l JavaScript "$here/window.js" 2>/dev/null)" = shown ]
}

# The macOS jobs of the latest attempt of a run, one per line: "<id> <status> <conclusion> <label> <runner> <age in seconds> <needs>",
# where <needs> is "windows" for a desktop job, "-" for what is empty. A job is one of them when it asks for a hosted macOS image or for a runner of this script.
macos_jobs() {
    gh api "$api/runs/$1/jobs?filter=latest&per_page=100" --jq ".jobs[] | select(.labels | any(startswith(\"macos-\") or startswith(\"$prefix\")))
        | [.id, .status, .conclusion // \"-\", ([.labels[] | select(startswith(\"$prefix\"))] + .labels)[0], (if (.runner_name // \"\") == \"\" then \"-\" else \"taken\" end),
           (now - (.created_at | fromdate) | floor), (if .name | startswith(\"desktop\") then \"windows\" else \"-\" end)] | map(tostring) | join(\" \")"
}
others_running() {
    gh api "$api/runs/$1/jobs?filter=latest&per_page=100" --jq "[.jobs[] | select((.labels | any(startswith(\"macos-\") or startswith(\"$prefix\")) | not)
        and .status != \"completed\")] | length"
}
# Whether GitHub gave up looking for a runner, which it only tells in words. Answers like the checks below.
abandoned() {   # abandoned <job>
    local text
    text="$(gh api "repos/$repo/check-runs/$1/annotations" --jq '.[].message')" || return 2
    grep -q "was not acquired by Runner" <<<"$text"
}
# Whether a run is still that of the head of its branch: starting an older one again would cancel the newer one.
current() {
    local branch commit
    read -r branch commit <<<"$(gh api "$api/runs/$1" --jq '"\(.head_branch) \(.head_sha)"')"
    [ -n "${commit:-}" ] && [ "$(gh api "repos/$repo/branches/$branch" --jq .commit.sha 2>/dev/null)" = "$commit" ]
}
# The variable is also the lock between Macs: it can only be created once. One left for a quarter of an hour is abandoned.
offer() {   # offer <run> <label>
    local stale
    stale="$(gh api "$api/variables/$variable" --jq '(now - (.updated_at | fromdate)) > 900' 2>/dev/null)"
    [ "$stale" = true ] && gh api -X DELETE "$api/variables/$variable" >/dev/null 2>&1
    gh api -X POST "$api/variables" -f name="$variable" -f value="{\"$1\":\"$2\"}" >/dev/null 2>&1
}
withdraw() {   # withdraw <run>: only what was offered for it; fails when it may still stand
    local value
    value="$(gh api --paginate "$api/variables?per_page=30" --jq ".variables[] | select(.name == \"$variable\") | .value")" || return 1
    case "$value" in *"\"$1\""*) gh api -X DELETE "$api/variables/$variable" >/dev/null || return 1 ;; esac
}

# Cancels a run and waits until it is over.
cancel() {
    gh api -X POST "$api/runs/$1/cancel" >/dev/null 2>&1
    local i
    for i in $(seq 1 40); do
        [ "$(gh api "$api/runs/$1" --jq .status 2>/dev/null)" = completed ] && return 0
        [ "$i" = 20 ] && gh api -X POST "$api/runs/$1/force-cancel" >/dev/null 2>&1
        sleep 3
    done
    return 1
}

# Starts again the macOS jobs of a run that were cancelled: one alone by itself, several with every job of the run that did not
# succeed, since GitHub cannot start a second job while the first one runs.
restart() {   # restart <run>; writes in "restarted" how many
    local jobs id
    jobs="$(macos_jobs "$1")" || return 1
    # Cancelled, or failed without ever getting a runner.
    local again='$2 == "completed" && ($3 == "cancelled" || ($3 == "failure" && $5 == "-"))'
    restarted="$(awk "$again" <<<"$jobs" | grep -c .)"
    [ "$restarted" != 0 ] || return 0
    if [ "$restarted" = 1 ]; then
        id="$(awk "$again { print \$1 }" <<<"$jobs")"
        gh api -X POST "$api/jobs/$id/rerun" >/dev/null
    else
        gh api -X POST "$api/runs/$1/rerun-failed-jobs" >/dev/null
    fi
}

# Gives back to the hosted runners the jobs that were not served to their end: they are started again without the variable.
give_back() {
    local jobs
    withdraw "$1" || return 1
    jobs="$(macos_jobs "$1")" && [ -n "$jobs" ] || return 1
    if awk -v p="$prefix" '$2 != "completed" && index($4, p) == 1 { found = 1 } END { exit !found }' <<<"$jobs"; then
        cancel "$1" || return 1
    elif [ "$(gh api "$api/runs/$1" --jq .status)" != completed ]; then
        return 0   # they already wait for a hosted runner, or have one
    fi
    current "$1" || return 0
    restart "$1" || return 1
    [ "$restarted" = 0 ] || log "run $1: given back to the hosted runners"
}

runner_pid=""
display_pid=""
# Stops the runner of a process group and waits until it is gone. It can outlive a watcher that was killed: the group is then
# read from the state, and only signalled while it still is a runner of this script.
stop_runner() {   # stop_runner <process group>
    local i
    [ -n "$1" ] && pgrep -g "$1" -f "$here/runner|run\.sh" >/dev/null || return 0
    log "stopping the runner of process group $1"
    kill -- "-$1" 2>/dev/null
    wait "$1" 2>/dev/null
    for i in $(seq 1 30); do
        kill -0 -- "-$1" 2>/dev/null || return 0
        sleep 1
    done
    kill -9 -- "-$1" 2>/dev/null
}
finish() {
    [ -n "$display_pid" ] && kill "$display_pid" 2>/dev/null
    display_pid=""
    [ -f "$state" ] || { release; return; }
    local run runner group
    read -r run runner group <"$state"
    stop_runner "${runner_pid:-$group}"
    runner_pid=""
    release   # only once the runner is gone: another repository may then start a job
    if [ "$runner" = served ]; then
        withdraw "$run" && rm -f "$state"
    elif give_back "$run"; then
        [ "$runner" != - ] && gh api -X DELETE "$api/runners/$runner" >/dev/null 2>&1   # gone by itself after its job
        rm -f "$state"
    fi
}
trap 'finish; rm -f "$here/lock"' EXIT
trap 'exit 1' INT TERM HUP

# The runner GitHub asks for today, checked against the digest it gives.
install_runner() {
    local file url digest
    read -r file url digest <<<"$(gh api "$api/runners/downloads" --jq '.[] | select(.os == "osx" and .architecture == "arm64") | "\(.filename) \(.download_url) \(.sha256_checksum)"')"
    [ -n "${digest:-}" ] || { log "no runner to download"; return 1; }
    [ "$(cat "$here/runner/.archive" 2>/dev/null)" = "$file" ] && return 0
    log "installing $file"
    rm -rf "$here/runner"
    mkdir -p "$here/runner"
    curl -fsSL --retry 3 -o "$here/runner.tar.gz" "$url" || return 1
    if [ "$(shasum -a 256 "$here/runner.tar.gz" | cut -d' ' -f1)" != "$digest" ]; then log "$file has another digest"; return 1; fi
    tar -xzf "$here/runner.tar.gz" -C "$here/runner" || return 1
    rm -f "$here/runner.tar.gz"
    echo "$file" >"$here/runner/.archive"
}

# The checks below answer 0 for yes, 1 for no, and 2 when GitHub did not answer: only a no is remembered.

# Whether the workflow a run uses reads the variable. For a pull request it is the one of the merge with its base.
reads_variable() {   # reads_variable <pull request, or develop> <commit>
    local text ref="refs/pull/$1/merge"
    [ "$1" != develop ] || ref="$2"
    text="$(gh api "repos/$repo/contents/.github/workflows/$workflow?ref=$ref" -H "Accept: application/vnd.github.raw" 2>/dev/null)" || return 2
    grep -q "$variable" <<<"$text"
}

# Whether the pull request is open, still at this commit, and all the code a run builds is the owner's or already in develop. The run of a pull request builds the merge of its
# head with its base, which can be another branch of a stack: both are looked at.
is_owners() {   # is_owners <pull request> <commit>
    local author base open head ref own
    read -r author base open head <<<"$(gh api "repos/$repo/pulls/$1" --jq '"\(.user.login) \(.base.ref) \(.state) \(.head.sha)"' 2>/dev/null)"
    [ -n "${head:-}" ] || return 2
    [ "$author" = "$owner" ] && [ "$open" = open ] && [ "$head" = "$2" ] || return 1
    for ref in "$2" "$base"; do
        # At most 250 commits are listed: with more, the count differs and the run is not taken.
        own="$(gh api "repos/$repo/compare/develop...$ref" --jq "([.commits[] | select(.author.login == \"$owner\")] | length) == .total_commits")" || return 2
        [ "$own" = true ] || return 1
    done
}

# Whether a commit is the last one of develop: what a push there builds is then in develop, and no newer run replaces it.
heads_develop() {   # heads_develop <commit>
    local head
    head="$(gh api "repos/$repo/branches/develop" --jq .commit.sha 2>/dev/null)" || return 2
    [ "$head" = "$1" ]
}

may_serve() {   # may_serve <pull request, or develop> <commit>
    if [ "$1" = develop ]; then heads_develop "$2"; else is_owners "$1" "$2"; fi
}

forget() { gh api "$api/runs/$1" --jq '"\(.id)/\(.run_attempt)"' >>"$skipped"; }

# Registers a runner for one job of the run and starts it.
start_runner() {   # start_runner <run> <label> <number>
    local config runner
    read -r runner config <<<"$(gh api -X POST "$api/runners/generate-jitconfig" -f name="$2-$3" -F runner_group_id=1 -f "labels[]=$2" \
        -f work_folder=_work --jq '"\(.runner.id) \(.encoded_jit_config)"')"
    [ -n "${config:-}" ] || { log "no runner can be registered"; return 1; }
    echo "$1 $runner" >"$state"

    # Runs before the first step of whatever job arrives, with what the runner itself says of it.
    cat >"$here/accept.sh" <<HOOK
#!/bin/bash
[ "\$GITHUB_REPOSITORY" = "$repo" ] && [ "\$GITHUB_RUN_ID" = "$1" ] && [ "\$GITHUB_ACTOR" = "$owner" ] && exit 0
echo "this runner was made for run $1 of $owner"
exit 1
HOOK
    chmod 700 "$here/accept.sh"

    # The job sees neither the environment of this script nor the usual home: its caches and settings stay apart. This is no
    # sandbox: it runs as the user, and is trusted because its code is theirs. Its PATH holds the system and the tools that
    # install.sh linked, not Homebrew's: the jobs check that no Node.js is reachable.
    mkdir -p "$here/home"
    # The logs of the runner before this one are kept: they say why it left.
    rm -rf "$here/runner/_work/WebFront" "$here/previous"
    mkdir -p "$here/previous"
    mv "$here/runner/_diag" "$here/runner.log" "$here/previous/" 2>/dev/null
    rm -f "$here/runner/.runner" "$here/runner/.credentials" "$here/runner/.credentials_rsaparams"
    # WEBFRONT_TEST_DISCREET_WINDOWS: the person at this Mac neither sees the windows of the tests nor loses the keyboard to them.
    # The windows the jobs open are only drawn on a display that is on. The runner itself needs nothing: the Mac is already held.
    caffeinate -u -t 5 &
    caffeinate -d -w $$ &
    display_pid=$!
    set -m   # a process group of its own, so that finish() can stop all of it
    (cd "$here/runner" && exec env -i HOME="$here/home" USER="$USER" LOGNAME="$USER" SHELL=/bin/bash LANG=en_US.UTF-8 TMPDIR="${TMPDIR:-/tmp}" \
        PATH="$here/tools:/usr/bin:/bin:/usr/sbin:/sbin" DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer \
        ACTIONS_RUNNER_HOOK_JOB_STARTED="$here/accept.sh" WEBFRONT_TEST_DISCREET_WINDOWS=1 \
        ./run.sh --jitconfig "$config") >"$here/runner.log" 2>&1 &
    runner_pid=$!
    set +m
    echo "$1 $runner $runner_pid" >"$state"
}

stop_display() {
    [ -n "$display_pid" ] && kill "$display_pid" 2>/dev/null
    display_pid=""
}

# Waits until the runner has served its job and left. It is stopped when, for two looks a minute apart, no job waits for it
# any more: one cancelled before it arrived would leave it waiting for ever. A look that GitHub did not answer says nothing.
wait_runner() {   # wait_runner <run> <label>
    local ticks=0 idle=0 open
    while kill -0 "$runner_pid" 2>/dev/null; do
        sleep 5
        ticks=$((ticks + 1))
        [ $((ticks % 12)) = 0 ] || continue
        open="$(labelled "$1" "$2" open)" || continue
        if [ "$open" = 0 ]; then idle=$((idle + 1)); else idle=0; fi
        [ "$idle" -ge 2 ] || continue
        log "run $1: no job waits for its runner any more, stopping it"
        kill -- "-$runner_pid" 2>/dev/null
    done
    runner_pid=""
    stop_display
}

# Jobs of the run that carry the label: all of them, or those not completed. Answers 2, and writes nothing, when GitHub did not
# answer: that is not the same as no job.
labelled() {   # labelled <run> <label> [open]
    local jobs
    jobs="$(macos_jobs "$1")" || return 2
    awk -v l="$2" -v open="${3:-}" '$4 == l && (open == "" || $2 != "completed") { n++ } END { print n + 0 }' <<<"$jobs"
}

# Jobs still to serve: those not completed and, while the run goes on, those expected that GitHub has not listed yet. One that
# is skipped is never listed with the label: the end of the run settles it. Answers 2 when GitHub did not answer.
remaining() {   # remaining <run> <label> <expected>
    local jobs open all status
    jobs="$(macos_jobs "$1")" || return 2   # both counts from one answer: a job may appear between two
    read -r open all <<<"$(awk -v l="$2" '$4 == l { all++; if ($2 != "completed") open++ } END { print open + 0, all + 0 }' <<<"$jobs")"
    if [ "$all" -lt "$3" ]; then
        status="$(gh api "$api/runs/$1" --jq .status)" || return 2
        [ "$status" = completed ] || open=$((open + $3 - all))
    fi
    echo "$open"
}

serve() {   # serve <run>
    local run="$1" label number i expected left now
    label="$prefix$(uuidgen | tr '[:upper:]' '[:lower:]')"
    install_runner || return 1
    choose "$run"
    [ "$choice" = ready ] || return 0   # a hosted runner came meanwhile
    borrow || { log "run $run: another repository is using this Mac"; return 0; }

    offer "$run" "$label" || return 0   # another Mac is taking a job
    echo "$run -" >"$state"
    covered=""
    log "run $run: no hosted runner, taking its macOS jobs here"
    cancel "$run" || { log "run $run: cannot be cancelled"; return 1; }
    start_runner "$run" "$label" 1 || return 1

    current "$run" || { log "run $run: replaced by a newer one"; return 1; }
    restart "$run" || return 1
    [ "$restarted" != 0 ] || { log "run $run: nothing to start again"; return 1; }
    for i in $(seq 1 60); do
        sleep 5
        now="$(labelled "$run" "$label")" && [ "$now" -ge "$restarted" ] && break
        kill -0 "$runner_pid" 2>/dev/null || break
    done
    withdraw "$run"   # read once: a later manual rerun asks for a hosted runner again
    if [ -z "$now" ]; then
        log "run $run: GitHub does not answer, its runner is left to its job"
    elif [ "$now" -lt "$restarted" ] && kill -0 "$runner_pid" 2>/dev/null; then
        log "run $run: its workflow does not ask for this runner"
        forget "$run"
        return 1
    fi

    # Seen all at once, they are only waited for to their end; otherwise one may still be to come.
    if [ "${now:-0}" -ge "$restarted" ]; then expected=0; left="$now"; else expected="$restarted"; left="$restarted"; fi
    number=1
    while true; do
        wait_runner "$run" "$label"
        for i in 1 2 3 4 5 6; do
            sleep 5
            now="$(remaining "$run" "$label" "$expected")" && [ "$now" -lt "$left" ] && break
        done
        # The state stays until finish() can ask GitHub what is left, now or at the next start.
        [ -n "$now" ] || { log "run $run: the runner left and GitHub does not answer"; return 1; }
        [ "$now" -lt "$left" ] || { log "run $run: the runner stopped before the end of its job"; return 1; }
        left="$now"
        [ "$left" != 0 ] || break
        number=$((number + 1))
        start_runner "$run" "$label" "$number" || return 1
    done
    # Served to their end, whatever the result: finish() starts none of them again. It only withdraws a variable that an outage kept.
    log "run $run: done on this Mac"
    echo "$run served" >"$state"
    withdraw "$run" && rm -f "$state"
    release
    served=1
}

# What an instance that was killed left behind.
if [ -f "$state" ]; then
    log "cleaning up after an interrupted run"
    finish
    [ -f "$state" ] && exit 1
fi
[ "${1:-}" = --clean ] && exit 0   # only that (install.sh --uninstall)

# What can be done with a run now, in "choice": ready (macOS jobs wait for a runner and nothing else runs), later (they wait,
# but cannot be taken yet), never (nothing for this Mac to do), and unknown when GitHub did not answer.
choose() {   # choose <run>
    local jobs queued ended oldest id others
    choice=unknown
    jobs="$(macos_jobs "$1")" || return
    queued="$(awk '$2 == "queued" && $5 == "-"' <<<"$jobs" | grep -c .)"
    local never_ran='$2 == "completed" && ($3 == "cancelled" || $3 == "failure") && $5 == "-"'
    ended="$(awk "$never_ran" <<<"$jobs" | grep -c .)"
    others="$(others_running "$1")" || return
    if awk '$2 != "completed" && !($2 == "queued" && $5 == "-") { found = 1 } END { exit !found }' <<<"$jobs"; then
        choice=later   # a macOS job runs on a hosted runner: cancelling would lose it
    elif [ "$queued" != 0 ]; then
        oldest="$(awk '$2 == "queued" && $6 > m { m = $6 } END { print m + 0 }' <<<"$jobs")"
        choice=later
        [ "$oldest" -ge "$delay" ] && [ "$others" = 0 ] && choice=ready
    elif [ "$ended" != 0 ]; then
        for id in $(awk "$never_ran { print \$1 }" <<<"$jobs"); do
            abandoned "$id"
            case $? in
                0) ;;
                1) choice=never; return ;;
                *) return ;;
            esac
        done
        choice=later
        [ "$others" = 0 ] && choice=ready
    elif [ "$others" = 0 ]; then
        choice=never
    else
        choice=later   # the macOS jobs may not be created yet
    fi
    # All the macOS jobs of a run start together: one that needs windows holds the others back.
    if [ "$choice" = ready ] && awk '$7 == "windows" && ($2 == "queued" || $3 == "cancelled" || $3 == "failure") && $5 == "-" { found = 1 } END { exit !found }' <<<"$jobs" &&
        ! shows_windows; then
        [ -n "$covered" ] || log "run $1: waits until this session shows windows (locked, or under a full screen application)"
        covered=1
        choice=later
    fi
}

# Writes in "chosen" the run to serve, and nothing when none can be now. Answers 0 when jobs of the owner wait, 1 when none
# do, 2 when GitHub did not answer. A run that failed is looked at for a day: GitHub may have given up while the Mac slept.
look() {
    local waiting=1 status run attempt source commit
    : >"$here/chosen"
    for status in queued in_progress failure; do
        gh api "$api/workflows/$workflow/runs?status=$status&per_page=100" --jq ".workflow_runs[]
            | select(.head_repository.full_name == \"$repo\" and .actor.login == \"$owner\")
            | (if .event == \"pull_request\" then .pull_requests[0].number elif .event == \"push\" and .head_branch == \"develop\" then \"develop\" else null end) as \$source
            | select(\$source)
            | select(.status != \"completed\" or (now - (.run_started_at | fromdate)) < 86400)
            | \"\(if \$source == \"develop\" then 0 else 1 end) \(.run_started_at) \(.id) \(.run_attempt) \(\$source) \(.head_sha)\"" || return 2
    done >"$here/runs"
    while read -r _ _ run attempt source commit; do
        grep -qx "$run/$attempt" "$skipped" 2>/dev/null && continue
        choose "$run"
        case "$choice" in
            never) echo "$run/$attempt" >>"$skipped"; continue ;;
            unknown) continue ;;
        esac
        may_serve "$source" "$commit" && reads_variable "$source" "$commit"
        case $? in
            0) waiting=0 ;;
            1) echo "$run/$attempt" >>"$skipped"; continue ;;
            *) continue ;;
        esac
        [ "$choice" = ready ] || continue
        echo "$run" >"$here/chosen"
        break
    done < <(sort -r "$here/runs")   # the pull requests before develop, the latest first: it is the one its author is working on
    return $waiting
}

awake=""
covered=""
failures=0
while true; do
    look
    case $? in
        0) failures=0 ;;
        1) break ;;
        *) failures=$((failures + 1)); [ "$failures" -lt 5 ] || break ;;
    esac
    read -r run <"$here/chosen" || run=""
    [ -n "$run" ] || on_mains || break   # on battery, waiting is left to the next start by launchd
    [ -n "$awake" ] || { caffeinate -is -w $$ & awake=$!; }   # until this script ends, whatever the way
    served=""
    if [ -n "$run" ]; then
        serve "$run"
        finish   # nothing to do when the job was served to its end
        [ -f "$state" ] && exit 1
        [ -n "$served" ] && continue   # another may be ready; after a failure, the pause keeps from insisting
    fi
    sleep 60 &
    wait $!   # not in the foreground, where a signal would wait for its end
done
exit 0
