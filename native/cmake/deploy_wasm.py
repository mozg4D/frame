"""Publish the compiled core with the integrity value used by its web hosts."""
import base64
import json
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

# Keep listTools synchronous even before WebAssembly has finished loading.
header = (root / "native/src/editor/command_service.hpp").read_text(encoding="utf-8")
entries = re.findall(r'"([\w.]+)", "([^"]+)",\s*R"json\((.*?)\)json"', header)
registry = {name: [help_text, json.loads(schema)] for name, help_text, schema in entries}
numbers = dict(re.findall(r"(\w+) = (\d+)", header.split("enum class HistoryPolicy")[0]))
operations = {name: int(numbers[key]) for key, name in re.findall(r'\{Operation::(\w+), "([\w.]+)"\}', header)}
if len(operations) != len(numbers) or len(set(operations.values())) != len(numbers):
    raise SystemExit("Incomplete command entry points")
updated, count = re.subn(r"const editorOperations=.*?; // generated", lambda _:
    "const editorOperations=" + json.dumps(operations, separators=(",", ":")) + "; // generated", updated)
if count != 1:
    raise SystemExit("Expected one embedded command table")
if set(registry) != {"scene.ungroup", "scene.group", "scene.select", "scene.inspect", "edit.history", "api.batch"}:
    raise SystemExit("Incomplete portable command registry")
updated, count = re.subn(r"const editorCommands=.*?; // generated", lambda _:
    "const editorCommands=" + json.dumps(registry, separators=(",", ":")) + "; // generated", updated)
if count != 1:
    raise SystemExit("Expected one embedded editor registry")

out = root / "wasm/frame-core.wasm"
out.parent.mkdir(exist_ok=True)
if not out.exists() or out.read_bytes() != module:
    out.write_bytes(module)
if html != updated:
    shell.write_text(updated, encoding="utf-8", newline="\n")
print(f"[OK] {out.name} sha256-{digest}")
