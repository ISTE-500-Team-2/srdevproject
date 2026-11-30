#!/usr/bin/env python3
"""Build printable PDF and Word copies of the handoff guides.

Needs Pandoc 3, Node (for npx @mermaid-js/mermaid-cli) and Chrome/Chromium.
Set PANDOC and CHROME_BIN if they are not on PATH. Run from anywhere:
    python3 docs/print/build-handoff.py                   team guides into docs/print/
    python3 docs/print/build-handoff.py --studio PACKAGE  the studio's handoff folder

The studio edition is for The Collaboratory: a cover page on each document, the
package's version filled in, and links to repository files shown as plain text
(the studio may not have access to the repository). It writes
.local/handoff/studio-<version>/ with the numbered documents and the package.
"""
import argparse
import datetime
import os
import re
import zipfile
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DOCS = ROOT / 'docs'
PRINT = DOCS / 'print'
GUIDES = {
    'GET-STARTED.md': ('ARBOR-Get-Started', 'Get Started with ARBOR'),
    'BACKEND-GUIDE.md': ('ARBOR-Backend-Guide', 'ARBOR Backend and Server Guide'),
    'HARDWARE-GUIDE.md': ('ARBOR-Hardware-Guide', 'ARBOR Hardware Guide'),
    'SOURCE-HANDOFF.md': ('ARBOR-Source-Handoff', 'ARBOR Source Handoff'),
    'AWS-DEPLOYMENT.md': ('ARBOR-AWS-Deployment', 'ARBOR on AWS'),
    'SPONSOR-DATABASE-OVERVIEW.md': ('ARBOR-Database-Overview', 'ARBOR Database Overview'),
    'ENGINEER-DATABASE-OVERVIEW.md': ('ARBOR-Engineer-Database-Overview', 'ARBOR Database Guide for Engineers'),
    'DEPLOYMENT-PLAN.md': ('ARBOR-Deployment-Plan', 'ARBOR Deployment Plan'),
}
# The studio's folder, in reading order: (source under docs/, file name, title).
STUDIO = [
    ('print/studio/START-HERE.md', '1 Start Here', 'ARBOR: Start Here'),
    ('AWS-DEPLOYMENT.md', '2 Setting Up ARBOR on AWS', 'Setting Up ARBOR on AWS'),
    ('SPONSOR-DATABASE-OVERVIEW.md', '3 ARBOR Database Overview', 'ARBOR Database Overview'),
    ('HARDWARE-GUIDE.md', '4 ARBOR Hardware Guide', 'ARBOR Hardware Guide'),
]
# The Obsidian board's documents, copied as they are into the studio's folder.
BOARD_DOCS = ROOT / 'hardware' / 'obsidian' / 'v0.5.5-order-package'
BOARD = ('5 Obsidian Board', [
    '00-ORDER-INSTRUCTIONS-OBSIDIAN-v0.5.5.pdf',
    '2-documentation/OBSIDIAN-v0.5.5-design-report.pdf',
    '2-documentation/OBSIDIAN-v0.5.5-schematic.pdf',
    '5-other-manufacturers/OBSIDIAN-v0.5.5-assembly-drawing.pdf',
    '3-renders/OBSIDIAN-v0.5.5-top.png',
])
# Header lines the cover page replaces in the studio edition.
META = re.compile(r'^\*\*(For|Prepared by|Prepared for|Template|Describes|Date|Status|Package):\*\*.*$')
MERMAID = re.compile(r'```mermaid\n(.*?)```', re.S)
IMG = re.compile(r'<img src="([^"]+)"(?: width="(\d+)")?(?: alt="([^"]*)")?>')


def tool(env, default):
    found = os.environ.get(env) or shutil.which(default)
    if not found:
        sys.exit(f'Install {default} or set {env}.')
    return found


def render_mermaid(source, out, work):
    spec = work / 'mermaid.mmd'
    spec.write_text(source)
    puppeteer = work / 'puppeteer.json'
    puppeteer.write_text('{"executablePath": "%s", "args": ["--no-sandbox"]}' % CHROME)
    subprocess.run(['npx', '-y', '@mermaid-js/mermaid-cli@11.4.2', '-q', '-p', str(puppeteer),
                    '-b', 'white', '-s', '2', '-i', str(spec), '-o', str(out)],
                   check=True, env={**os.environ, 'PUPPETEER_SKIP_DOWNLOAD': '1'})


def studio_front(text, title, version, date):
    """Swap the document's own title and header lines for a cover page."""
    lines = text.split('\n')
    if lines and lines[0].startswith('# '):
        lines = lines[1:]
    while lines and (not lines[0].strip() or META.match(lines[0])):
        lines = lines[1:]
    cover = (f'<section class="cover"><p class="cover-kicker">ARBOR</p><h1 class="cover-title">{title}</h1>'
             '<p class="cover-for">For The Collaboratory · The Crafty Studio</p>'
             f'<p class="cover-meta">Version {version} · {date}<br>Prepared by Team ARBOR, RIT Senior Development Project</p></section>')
    return cover + '\n\n' + '\n'.join(lines)


def prepare(name, work, studio=None):
    text = (DOCS / name).read_text()
    if studio:
        for key, value in studio['tokens'].items():
            text = text.replace('{{' + key + '}}', value)
        if '{{' in text:
            sys.exit(f'{name}: unfilled {re.search(r"[{][{][^}]*[}][}]", text).group(0)}')
        text = studio_front(text, studio['title'], studio['tokens']['version'], studio['tokens']['date'])
    count = 0

    def diagram(match):
        nonlocal count
        count += 1
        png = work / f'{Path(name).stem}-diagram-{count}.png'
        render_mermaid(match.group(1), png, work)
        return f'![]({png}){{width=70%}}\n'

    def image(match):
        src, width, alt = match.group(1), match.group(2), match.group(3) or ''
        size = f'{{width={min(int(width) / 6.5, 100):.0f}%}}' if width else ''
        return f'![{alt}]({(DOCS / src).resolve()}){size}'

    text = MERMAID.sub(diagram, text)
    # A photo inside a table row fills its column; elsewhere keep the page-relative size.
    text = '\n'.join(IMG.sub(lambda m: re.sub(r'\{width=\d+%\}', '{width=%d%%}' % min(100, int(m.group(2) or 220) * 100 // 220), image(m)), line)
                     if line.startswith('|') else IMG.sub(image, line) for line in text.split('\n'))
    # Plain markdown images relative to docs/. Word can't take SVG without
    # rsvg-convert, so draw each SVG to PNG with the same Chrome.
    def plain(match):
        path = (DOCS / match.group(2)).resolve()
        if path.suffix == '.svg':
            size = re.search(r'width="(\d+)" height="(\d+)"', path.read_text())
            png = work / (path.stem + '.png')
            subprocess.run([CHROME, '--headless', '--no-sandbox', '--hide-scrollbars', '--force-device-scale-factor=2',
                            f'--window-size={size.group(1)},{size.group(2)}', f'--screenshot={png}', path.as_uri()],
                           check=True, stderr=subprocess.DEVNULL)
            path = png
        return f'![{match.group(1)}]({path}){{width=95%}}'

    text = re.sub(r'!\[([^\]]*)\]\((assets/[^)]+)\)', plain, text)
    out = work / Path(name).name
    out.write_text(text)
    return out


def render(source, title, out_dir, stem, work, studio=None):
    links = PRINT / ('studio-links.lua' if studio else 'links.lua')
    common = [PANDOC, str(source), '--from=gfm+attributes+implicit_figures', '--resource-path', str(DOCS),
              '--lua-filter', str(links), '--metadata', f'title={title}']
    if studio:
        common += ['--metadata', 'subtitle=For The Collaboratory · The Crafty Studio',
                   '--metadata', f'date=Version {studio["tokens"]["version"]} · {studio["tokens"]["date"]}']
    html = work / f'{stem}.html'
    css = ['--css', str(PRINT / 'sponsor.css')] + (['--css', str(PRINT / 'studio.css')] if studio else [])
    subprocess.run([*common, '--standalone', '--embed-resources', '--no-highlight', *css, '-o', str(html)], check=True)
    subprocess.run([CHROME, '--headless', '--no-sandbox', '--no-pdf-header-footer',
                    f'--print-to-pdf={out_dir / (stem + ".pdf")}', html.as_uri()],
                   check=True, stderr=subprocess.DEVNULL)
    subprocess.run([*common, '-o', str(out_dir / f'{stem}.docx')], check=True)
    print(out_dir / f'{stem}.pdf', out_dir / f'{stem}.docx')


def package_tokens(package):
    with zipfile.ZipFile(package) as z:
        version = z.read(next(n for n in z.namelist() if n.endswith('/VERSION.txt'))).decode()
    field = lambda name: re.search(rf'^{name}: (.+)$', version, re.M).group(1).strip()
    commit = field('Commit')
    built = datetime.date.fromisoformat(field('Commit date')[:10])
    digest = subprocess.run(['sha256sum', str(package)], capture_output=True, text=True, check=True).stdout.split()[0]
    return {'version': f'{field("Version label")}-{commit[:8]}', 'date': f'{built:%B} {built.day}, {built.year}',
            'package': package.name, 'sha256': digest}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--studio', type=Path, help='source package (.zip) to build the studio handoff folder for')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        if not args.studio:
            for name, (stem, title) in GUIDES.items():
                render(prepare(name, work), title, PRINT, stem, work)
            return
        tokens = package_tokens(args.studio.resolve())
        out_dir = ROOT / '.local' / 'handoff' / f'studio-{tokens["version"]}'
        shutil.rmtree(out_dir, ignore_errors=True)
        out_dir.mkdir(parents=True)
        for name, stem, title in STUDIO:
            studio = {'tokens': tokens, 'title': title}
            render(prepare(name, work, studio), title, out_dir, stem, work, studio)
        board = out_dir / BOARD[0]
        board.mkdir()
        for doc in BOARD[1]:
            shutil.copy2(BOARD_DOCS / doc, board / Path(doc).name)
        shutil.copy2(args.studio, out_dir / args.studio.name)
        print(out_dir)


PANDOC = tool('PANDOC', 'pandoc')
CHROME = tool('CHROME_BIN', 'google-chrome')
if __name__ == '__main__':
    main()
