"""Compile the canonical Scene Control runtime into the WebView2 host."""
from pathlib import Path
import re
import sys

SECTIONS = ("copy-json", "control-command", "control-surfaces", "program-runtime")
SECTION_RE = re.compile(
    r"^// === SECTION: ([a-z-]+) ===\r?\n(.*?)\r?\n// === END SECTION: \1 ===$",
    re.M | re.S,
)


def load_runtime(path: Path) -> str:
    raw = path.read_text(encoding="utf-8").replace("\r\n", "\n")
    found: dict[str, str] = {}
    cursor = 0
    for match in SECTION_RE.finditer(raw):
        for line in raw[cursor:match.start()].splitlines():
            stripped = line.strip()
            if stripped and not stripped.startswith("//"):
                raise ValueError(f"Unexpected code outside Scene Control sections in {path}: {stripped!r}")
        name = match.group(1)
        if name in found:
            raise ValueError(f"Duplicate Scene Control section {name!r} in {path}")
        found[name] = match.group(2)
        cursor = match.end()
    for line in raw[cursor:].splitlines():
        stripped = line.strip()
        if stripped and not stripped.startswith("//"):
            raise ValueError(f"Unexpected trailing code outside Scene Control sections in {path}: {stripped!r}")
    if tuple(found.keys()) != SECTIONS:
        raise ValueError(f"Expected sections {SECTIONS} in {path}, found {tuple(found.keys())}")
    return "\n".join(found[name] for name in SECTIONS) + "\n"


def main(argv: list[str]) -> None:
    if len(argv) != 3:
        raise SystemExit(f"Usage: {argv[0]} <scene_control_runtime.js> <frame_programs.inc>")
    source, output = map(Path, argv[1:])
    code = load_runtime(source)
    assert ')PROGRAM"' not in code and "function createSceneProgramPlans(" in code
    assert "function frameCopyJson(" in code and "function runControlCommand(" in code
    assert "function createControlSurfaces(" in code and "function createSceneProgramRuntime(" in code
    # Separate literal array entries stay below MSVC's string literal size limit.
    chunks = "".join('R"PROGRAM(' + code[i:i+4000] + ')PROGRAM",\n' for i in range(0, len(code), 4000))
    chunks = 'static constexpr std::string_view kProgramChunks[] = {\n' + chunks + '};\n'
    if not output.exists() or output.read_text(encoding="utf-8") != chunks:
        output.write_text(chunks, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main(sys.argv)
