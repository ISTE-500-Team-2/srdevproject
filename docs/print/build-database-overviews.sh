#!/usr/bin/env bash
# Rebuilds the printed database overviews (PDF and Word) from their Markdown sources.
# Run from any directory; needs Pandoc and Chrome/Chromium. No cloud access.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
cd "$root"
command -v pandoc >/dev/null || { echo 'Install Pandoc first.' >&2; exit 1; }
chrome=${CHROME_BIN:-'/Applications/Google Chrome.app/Contents/MacOS/Google Chrome'}
[[ -x "$chrome" ]] || { echo 'Set CHROME_BIN to your Chrome/Chromium executable.' >&2; exit 1; }
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT

build() { # source, output name, document title
  local src=$1 out=docs/print/$2 title=$3
  pandoc "$src" --resource-path=docs --lua-filter=docs/print/links.lua \
    --standalone --embed-resources --css docs/print/sponsor.css --css docs/print/database.css \
    --metadata pagetitle="$title" --metadata lang=en-US -o "$tmp/page.html"
  # Chrome writes a tagged PDF (headings, lists, tables) with bookmarks from the headings.
  "$chrome" --headless --no-pdf-header-footer --generate-pdf-document-outline \
    --print-to-pdf="$root/$out.pdf" "file://$tmp/page.html"
  # The first heading becomes the Word title; the rest keep their heading levels.
  pandoc "$src" --resource-path=docs --lua-filter=docs/print/links.lua \
    --shift-heading-level-by=-1 --metadata lang=en-US -o "$out.docx"
}

build docs/SPONSOR-DATABASE-OVERVIEW.md ARBOR-Database-Overview 'ARBOR Database Overview'
build docs/ENGINEER-DATABASE-OVERVIEW.md ARBOR-Engineer-Database-Overview 'The Collaboratory: Database Overview (engineer guide)'
