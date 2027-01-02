"""Serve Frame and its static assets on localhost."""
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import argparse

parser = argparse.ArgumentParser()
parser.add_argument('--port', type=int, default=56116)
args = parser.parse_args()

class Handler(SimpleHTTPRequestHandler):
    extensions_map = {**SimpleHTTPRequestHandler.extensions_map, '.wasm': 'application/wasm'}

    def __init__(self, *values, **kwargs):
        super().__init__(*values, directory=str(Path(__file__).resolve().parent.parent), **kwargs)

    def end_headers(self):
        self.send_header('Cache-Control', 'no-store')
        super().end_headers()

server = ThreadingHTTPServer(('127.0.0.1', args.port), Handler)
print(f'Frame: http://127.0.0.1:{server.server_port}/index.html', flush=True)
server.serve_forever()
