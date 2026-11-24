#!/usr/bin/env python3
"""Build printable PDF and Word copies of the handoff guides.

Needs Pandoc 3, Node (for npx @mermaid-js/mermaid-cli) and Chrome/Chromium.
Set PANDOC and CHROME_BIN if they are not on PATH. Run from anywhere:
    python3 docs/print/build-handoff.py
"""
import os
import re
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
}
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


def prepare(name, work):
    text = (DOCS / name).read_text()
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
    out = work / name
    out.write_text(text)
    return out


def main():
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        for name, (stem, title) in GUIDES.items():
            source = prepare(name, work)
            common = [PANDOC, str(source), '--from=gfm+attributes+implicit_figures', '--resource-path', str(DOCS),
                      '--lua-filter', str(PRINT / 'links.lua'), '--metadata', f'title={title}']
            html = work / f'{stem}.html'
            subprocess.run([*common, '--standalone', '--embed-resources', '--no-highlight',
                            '--css', str(PRINT / 'sponsor.css'), '-o', str(html)], check=True)
            subprocess.run([CHROME, '--headless', '--no-sandbox', '--no-pdf-header-footer',
                            f'--print-to-pdf={PRINT / (stem + ".pdf")}', html.as_uri()],
                           check=True, stderr=subprocess.DEVNULL)
            subprocess.run([*common, '-o', str(PRINT / f'{stem}.docx')], check=True)
            print(PRINT / f'{stem}.pdf', PRINT / f'{stem}.docx')


PANDOC = tool('PANDOC', 'pandoc')
CHROME = tool('CHROME_BIN', 'google-chrome')
if __name__ == '__main__':
    main()
