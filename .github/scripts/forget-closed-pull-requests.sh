#!/usr/bin/env bash
# Deletes the GitHub Actions caches of the pull requests that are closed: nothing can read them any more, and they push those of
# develop out of the 10 GB of the repository (#966, docs/BUILD_TIME_STUDY.md).
#
# Usage: GH_TOKEN=<token> GITHUB_REPOSITORY=<owner/name> [LIMIT=600] [DRY_RUN=1] forget-closed-pull-requests.sh
#
# At most LIMIT caches a run, the largest first: the token of a job has 1000 requests an hour for the whole repository, and
# each cache is one request. What is left goes with the next run.
set -euo pipefail

limit="${LIMIT:-600}"
[[ "$limit" =~ ^[1-9][0-9]*$ ]] || { echo "LIMIT must be a positive integer, not '$limit'" >&2; exit 2; }
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

gh api --paginate "repos/$GITHUB_REPOSITORY/actions/caches?per_page=100" \
  --jq '.actions_caches[] | select(.ref | test("^refs/pull/[0-9]+/merge$")) | [.size_in_bytes, .id, (.ref | split("/")[2])] | @tsv' > "$work/caches"
cut -f3 "$work/caches" | sort -u > "$work/numbers"
: > "$work/closed"
while read -r number; do
  state="$(gh api "repos/$GITHUB_REPOSITORY/pulls/$number" --jq .state < /dev/null)"
  if [ "$state" = closed ]; then echo "$number" >> "$work/closed"; fi
done < "$work/numbers"

awk -F'\t' 'NR == FNR { closed[$1]; next } $3 in closed' "$work/closed" "$work/caches" | sort -rn > "$work/useless"
head -n "$limit" "$work/useless" > "$work/chosen"
size() { awk -F'\t' '{ bytes += $1 } END { printf "%d MiB", bytes / 1048576 }' "$1"; }
echo "Closed pull requests: $(wc -l < "$work/closed"), with $(wc -l < "$work/useless") caches ($(size "$work/useless"))"
echo "To delete in this run: $(wc -l < "$work/chosen") ($(size "$work/chosen"))"
if [ -n "${DRY_RUN:-}" ]; then exit 0; fi

deleted=0
while IFS=$'\t' read -r _ id _; do
  if message="$(gh api --silent -X DELETE "repos/$GITHUB_REPOSITORY/actions/caches/$id" 2>&1 < /dev/null)"; then
    deleted=$((deleted + 1))
  elif [[ "$message" != *"HTTP 404"* ]]; then  # one that GitHub evicted meanwhile is not an error
    echo "Cache $id was not deleted: $message" >&2
    exit 1
  fi
done < "$work/chosen"
echo "Deleted: $deleted"
