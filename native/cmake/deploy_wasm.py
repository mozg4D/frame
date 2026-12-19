"""Publish the compiled core with the integrity value used by its web hosts."""
import base64
import hashlib
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[2]
module = Path(sys.argv[1]).read_bytes()
if not module.startswith(b"\0asm\1\0\0\0"):
    raise SystemExit("Invalid WASM module")
digest = base64.b64encode(hashlib.sha256(module).digest()).decode("ascii")
shell = root / "index.html"
html = shell.read_text(encoding="utf-8")
updated, count = re.subn(r'<meta name="frame-wasm" content="[^"]+">',
                         f'<meta name="frame-wasm" content="sha256-{digest}">', html)
if count != 1:
    raise SystemExit("Expected exactly one Frame WASM integrity value")

out = root / "wasm/frame-core.wasm"
out.parent.mkdir(exist_ok=True)
if not out.exists() or out.read_bytes() != module:
    out.write_bytes(module)
if html != updated:
    shell.write_text(updated, encoding="utf-8", newline="\n")
print(f"[OK] {out.name} sha256-{digest}")
