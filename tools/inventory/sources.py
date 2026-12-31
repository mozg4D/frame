"""Inputs for the unified editor inventory. Scan the working tree, including new files."""
import json
from pathlib import Path
import re
import subprocess

from routes import Scan


def read(path):
    return Path(path).read_text(encoding='utf-8')


def scan_sources():
    scan = Scan()
    index = json.loads(subprocess.check_output(['node', 'tools/index-map.mjs', '--json']))
    paths = subprocess.check_output(['git', 'ls-files', '-co', '--exclude-standard', '-z',
                                     'native/src', 'native/wasm', 'native/shaders', 'plugins',
                                     'tools/file-*.mjs', 'index.html', 'frame-sw.js', 'native/CMakeLists.txt',
                                     'native/cmake/pack_programs.py']).decode().split('\0')
    sources = {p: read(p) for p in sorted(set(paths)) if p and '/tests/' not in p and Path(p).exists() and
               (Path(p).name == 'CMakeLists.txt' or Path(p).suffix in
                {'.cpp', '.h', '.hpp', '.slang', '.js', '.mjs', '.html', '.json', '.cmake', '.py'})}
    html = sources['index.html']
    lines = html.split('\n')
    for b in index['blocks']:
        if b['tag'] != 'script':
            continue
        block, start = b['id'], b['startLine']
        source = '\n'.join(lines[start-1:b['endLine']])
        body = source.split('>', 1)[1].rsplit('</script>', 1)[0]
        if block == 'frame-core':
            b['language'] = 'wasm'
        elif block.endswith('-shell'):
            b['language'] = 'html'
        elif block.endswith('-wgsl') or block in {'frame-unite-filter', 'frame-camera-aa', 'frame-normal-map-kernel'}:
            b['language'] = 'wgsl'
        else:
            b['language'] = 'js'
            b['bodyBytes'] = len(body.encode('utf-8'))
            scan.parse('index.html', block, body, start)
    for path, source in sources.items():
        if path.endswith(('.mjs', '.js')):
            scan.parse(path, Path(path).stem, source)
        if path.endswith(('.cpp', '.hpp', '.h')):
            scan.parse(path, Path(path).stem, source, lang='cpp')
        if path.endswith('/scene_control_host.cpp'):
            # C++ splits the runtime at raw-string boundaries, sometimes mid-line.
            # Shared program bodies are already indexed in the main HTML script.
            glue = r'\)FRAME_SC_2"\n};\n#include "frame_programs.inc"\nstatic constexpr std::string_view kShellEnd\[\] = {\nR"FRAME_SC_3\('
            shell = re.sub(glue, lambda m: '\n' * m[0].count('\n'), source)
            shell = re.sub(r'\)FRAME_SC_\w+",\nR"FRAME_SC_\w+\(', '\n', shell)
            for match in re.finditer(r'<script>(.*?)</script>', shell, re.S):
                scan.parse(path, 'WebView2', match[1], 1 + shell.count('\n', 0, match.start()))
    for fragment in scan.embedded:
        scan.parse(*fragment)
    return scan, sources, index
