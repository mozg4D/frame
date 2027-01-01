"""Publish the compiled core with the integrity value used by its web hosts."""
import base64
import gzip
import json
from command_catalog import read_catalog
from frame_value import value_wire
from material_layout import material_binding
import hashlib
from pathlib import Path
import re
import sys
from tempfile import NamedTemporaryFile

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

payload = base64.b64encode(gzip.compress(module, compresslevel=9, mtime=0)).decode("ascii")
updated, count = re.subn(r'(<script id="frame-core" type="text/plain">)[^<]*(</script>)',
                         lambda m: m[1] + payload + m[2], updated)
if count != 1:
    raise SystemExit("Expected exactly one embedded Frame core")

# Keep listTools synchronous during WASM startup. This projection contains
# descriptions and schema data only. Admission runs in CommandService.
editor = root / "native/src/editor"
header = (editor / "command_service.hpp").read_text(encoding="utf-8")
catalog = (editor / "command_catalog.cpp").read_text(encoding="utf-8")
ops = re.search(r"enum class Operation : uint32_t \{([^{}]+)\}", header)[1]
numbers = dict(re.findall(r"(\w+) = (\d+),", ops))
rows = read_catalog(catalog)
if len(numbers) != len(rows):
    raise SystemExit("Operation count differs from the catalogue")


def js(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":")).replace("</", r"<\/")


material = material_binding((editor.parent / "scene/material.hpp").read_text(encoding="utf-8"),
                            (editor / "material_edit.cpp").read_text(encoding="utf-8"), html)
begin, end = "// generated material bindings\n", "\n// end material bindings"
updated, count = re.subn(begin + ".*?" + end, lambda _: begin + material + end, updated, flags=re.S)
if count != 1:
    raise SystemExit("Expected one material binding")

units = (root / "native/src/core/units.hpp").read_text(encoding="utf-8")
labels, scales = zip(*re.findall(r'\{"(\w+)", ([\de.+-]+)\}', units))
for name, values in (("units", [repr(x) for x in labels]), ("unitMillimeters", scales)):
    updated, count = re.subn(rf"const {name}=\[.*?\]; // generated", lambda _:
        f"const {name}=[{','.join(values)}]; // generated", updated)
    if count != 1:
        raise SystemExit(f"Expected one {name} table")

for label, path, namespace in (
    ("document history", "scene/documentation.hpp", "frame::doc::history"),
):
    wire = (root / "native/src" / path).read_text(encoding="utf-8")
    begin, end = "    // generated " + label + "\n", "\n    // end " + label
    updated, count = re.subn(begin + ".*?" + end,
        lambda _: begin + value_wire(wire, namespace) + end, updated, flags=re.S)
    if count != 1:
        raise SystemExit(f"Expected one {label} binding")

shading = next(rule["properties"]["shading"]["enum"] for _, name, _, _, rule in rows if name == "view.set")
updated, count = re.subn(r"const viewShadingNames=.*?; // generated", lambda _:
    "const viewShadingNames=" + js(shading) + "; // generated", updated)
if count != 1:
    raise SystemExit("Expected one view shading table")

views = (editor / "view_state.hpp").read_text(encoding="utf-8")
defaults = re.search(r"kDefaultShading\{([^{}]+)\}", views)[1]
for name, value in (("defaultViewShadings", [shading[int(n)] for n in re.findall(r"(\d+)u", defaults)]),
                    ("FLOATING_ORIGIN_REBASE_RADIUS", float(re.search(r"kRebaseRadiusMm = ([\d.]+);", views)[1]))):
    updated, count = re.subn(rf"const {name}=.*?; // generated",
                              lambda _: f"const {name}={js(value)}; // generated", updated)
    if count != 1:
        raise SystemExit(f"Expected one {name} declaration")

mask = re.search(r"enum class Admission : uint32_t \{([^{}]+)\}", header)[1]
bits = {k: int(v) for k, v in re.findall(r"(\w+) = (\d+)", mask)}
updated, count = re.subn(r"const Admission=.*?; // generated", lambda _:
    "const Admission=" + js(bits) + "; // generated", updated)
if count != 1 or not bits:
    raise SystemExit("Expected one command admission mask")

def host_enum(name, path, pattern):
    global updated
    block = path.read_text(encoding="utf-8").split("enum " + name, 1)[1].split("};", 1)[0]
    label = name.split()[-1]
    items = {k: 1 << int(v) if label == "HostMeshMetaFlags" else int(v)
             for k, v in re.findall(pattern, block)}
    updated, n = re.subn(r"const " + label + r"=.*?; // generated", lambda _:
                         "const " + label + "=" + js(items) + "; // generated", updated)
    if n != 1 or not items:
        raise SystemExit("Missing host enum " + label)


host_enum("class HostNotice", editor / "host_effects.hpp", r"(\w+)\s*=\s*(\d+)u")
host_enum("class HostAccess", editor / "host_effects.hpp", r"(\w+)\s*=\s*(\d+)u")
host_enum("HostMeshMetaFlags", editor.parent / "scene" / "scene_store.hpp", r"kHostMesh(\w+)\s*=\s*1u << (\d+)")

# Share immutable subtrees across descriptors, including vector and panel
# definitions. listTools returns a detached copy to each caller.
shapes = {}


def collect(node):
    if isinstance(node, dict):
        if "enum" in node and any(not isinstance(v, str) or not v.isascii() or len(v) > 64 for v in node["enum"]):
            raise SystemExit("Command enum exceeds the compact discriminator format")
        for value in node.values():
            collect(value)
        if "type" in node or "anyOf" in node or "enum" in node:
            key = js(node)
            shapes[key] = shapes.get(key, 0) + 1
    elif isinstance(node, list):
        for entry in node:
            collect(entry)


def emit(node):
    if isinstance(node, dict):
        if (key := js(node)) in shared:
            return shared[key]
        fields = set(node)
        if (node.get("type") == "object" and node.get("additionalProperties") is False and
                fields <= {"type", "properties", "additionalProperties", "required"}):
            props = emit(node["properties"])
            return "object(" + ",".join([props] + [js(k) for k in node.get("required", [])]) + ")"
        if (node.get("type") == "array" and "items" in node and
                fields <= {"type", "items", "maxItems", "minItems"}):
            args = [emit(node["items"])]
            if "maxItems" in node or "minItems" in node:
                args.append(js(node.get("maxItems")))
            if "minItems" in node:
                args.append(js(node["minItems"]))
            return "array(" + ",".join(args) + ")"
        return "{" + ",".join(js(k) + ":" + emit(v) for k, v in node.items()) + "}"
    if isinstance(node, list):
        return "[" + ",".join(emit(v) for v in node) + "]"
    return js(node)


for _, _, _, _, schema in rows:
    collect(schema)
shared = {}
lines = ["""const commandCatalog=(()=>{
        const object=(properties,...required)=>({
          type:'object',properties,additionalProperties:false,...required.length&&{required}
        });
        const array=(items,maxItems,minItems)=>({
          type:'array',items,...maxItems!=null&&{maxItems},...minItems!==undefined&&{minItems}
        });"""]
for key, uses in shapes.items():
    if uses > 1 and len(key) * (uses - 1) > 32:
        alias = "shape" + str(len(shared))
        lines.append(f"        const {alias}={emit(json.loads(key))};")
        shared[key] = alias
lines.append("        return {")
for i, (op, name, options, description, raw) in enumerate(rows, start=1):
    if not name.isascii() or int(numbers[op]) != i:
        raise SystemExit(f"Unexpected operation ordinal for {name}")
    flags = options.split(" | ")
    details = {}
    if "Authoring" in flags:
        details["authoringData"] = True
    if "DataOnly" in flags or "Authoring" in flags:
        details["dataOnly"] = "DataOnly" in flags
    if "Coordination" in flags:
        details["coordination"] = True
    suffix = "," + js(details) if details else ""
    lines.append(f"          {js(name)}:[{i},{js(description)},{emit(raw)},"
                 f"{js('ReadOnly' in flags)}{suffix}],")
lines.extend(["        };", "      })(); // generated"])
updated, count = re.subn(r"const commandCatalog=.*?;(?: // generated)+", lambda _: "\n".join(lines), updated, flags=re.S)
if count != 1:
    raise SystemExit("Expected one embedded command catalogue")

if html != updated:
    with NamedTemporaryFile(dir=root, delete=False) as staging:
        staged = Path(staging.name)
        staging.write(updated.encode("utf-8"))
    try:
        if shell.read_text(encoding="utf-8") != html:
            raise SystemExit("index.html changed during packaging. Rerun deploy_wasm.py.")
        staged.replace(shell)
    finally:
        staged.unlink(missing_ok=True)
print(f"[OK] Embedded {len(module)} WASM bytes in index.html sha256-{digest}")
