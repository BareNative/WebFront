#!/usr/bin/env bash
# Offline tests of forget-closed-pull-requests.sh: a `gh` of their own answers for GitHub and records what is deleted.
set -euo pipefail
script="$(cd -- "$(dirname -- "$0")" && pwd)/forget-closed-pull-requests.sh"
work="$(mktemp -d)"
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/bin"
cat > "$work/bin/gh" <<'STUB'
#!/usr/bin/env bash
case "$*" in
  *"-X DELETE"*)
    id="${*: -1}"; id="${id##*/}"
    if [ "$id" = "${GONE:-}" ]; then echo "gh: Not Found (HTTP 404)" >&2; exit 1; fi
    if [ "$id" = "${REFUSED:-}" ]; then echo "gh: rate limit exceeded (HTTP 403)" >&2; exit 1; fi
    echo "$id" >> "$STUB_WORK/deleted" ;;
  # What the --jq filter of the script gives: size, identifier, pull request. 7 and 9 are closed, 8 is open.
  *"/actions/caches?"*) printf '100\t71\t7\n9000\t81\t8\n300\t91\t9\n200\t72\t7\n' ;;
  *"/pulls/8 "*) echo open ;;
  *"/pulls/"*) if [ -n "${NO_ANSWER:-}" ]; then echo "gh: HTTP 502" >&2; exit 1; fi; echo closed ;;
  *) echo "unexpected: gh $*" >&2; exit 1 ;;
esac
STUB
chmod +x "$work/bin/gh"

# Runs the script with these variables, and compares its status and what it deleted, in order.
expect() {
  local description="$1" wanted_status="$2" wanted_deleted="$3" status=0
  shift 3
  : > "$work/deleted"
  env PATH="$work/bin:$PATH" STUB_WORK="$work" GITHUB_REPOSITORY=owner/name "$@" bash "$script" > "$work/output" 2>&1 || status=$?
  local deleted
  deleted="$(tr '\n' ' ' < "$work/deleted")"
  if [ "$status" != "$wanted_status" ] || [ "$deleted" != "$wanted_deleted" ]; then
    echo "FAILED: $description: status $status, deleted '$deleted'" >&2
    cat "$work/output" >&2
    exit 1
  fi
}

expect "the caches of closed pull requests, the largest first" 0 "91 72 71 "
expect "no more than the limit" 0 "91 72 " LIMIT=2
expect "nothing in a dry run" 0 "" DRY_RUN=1
expect "a cache that is already gone" 0 "91 71 " GONE=72
expect "a refusal is an error" 1 "91 " REFUSED=72
expect "a pull request without an answer deletes nothing" 1 "" NO_ANSWER=1
expect "a limit that is not a number" 2 "" LIMIT=all
echo "forget-closed-pull-requests.sh: 7 checks passed"
