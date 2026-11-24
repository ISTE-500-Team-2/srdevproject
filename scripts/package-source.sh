#!/usr/bin/env bash
# Build the source handoff package from one committed revision.
#   scripts/package-source.sh [label] [commit]    defaults: handoff-01, HEAD
# Only files tracked in git are included, so local secrets, .env files,
# backups, node_modules and build output never enter the archive.
set -euo pipefail
label=${1:-handoff-01}
rev=${2:-HEAD}
[[ "$label" =~ ^[A-Za-z0-9._-]+$ ]] || { echo 'Label may contain only letters, digits, dot, dash and underscore.' >&2; exit 1; }
root=$(git rev-parse --show-toplevel)
cd "$root"
sha=$(git rev-parse --verify "$rev^{commit}")
if [[ "$rev" == HEAD && -n "$(git status --porcelain --untracked-files=no)" ]]; then
  echo 'Uncommitted changes would not be in the package. Commit them first.' >&2
  exit 1
fi
name="arbor-source-$label-${sha:0:8}"
out="$root/.local/handoff"
mkdir -p "$out"
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
{
  echo "ARBOR source package"
  echo "Version label: $label"
  echo "Commit: $sha"
  echo "Commit date: $(git show -s --format=%cI "$sha")"
  echo "Built: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
  echo "Repository: https://github.com/ISTE-500-Team-2/srdevproject"
  echo
  echo "Start with docs/SOURCE-HANDOFF.md."
} > "$work/VERSION.txt"
git archive --format=zip --prefix="$name/" --add-file="$work/VERSION.txt" -o "$out/$name.zip" "$sha"
(cd "$out" && sha256sum "$name.zip" > "$name.zip.sha256")
echo "$out/$name.zip"
cat "$out/$name.zip.sha256"
