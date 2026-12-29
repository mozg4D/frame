"""Compile the editor's Scene Control modules into the WebView2 host."""
from pathlib import Path
import re
import sys

html, output = map(Path, sys.argv[1:])
scripts = re.findall(r"<script\b[^>]*>(.*?)</script>", html.read_text(encoding="utf-8"), re.S)
script, = (s for s in scripts if "function createSceneProgramRuntime(" in s)
kernel, = (s for s in scripts if s.startswith("function FrameSplineKernel("))
code = (kernel[kernel.index("function frameValueKey("):kernel.index("if(keysOnly)")] +
        script[script.index("function frameCopyJson("):script.index("const FrameParameters=")] +
        script[script.index("function runControlCommand("):script.index("const FrameSceneControl=")] +
        script[script.index("function createControlSurfaces("):script.index(" const {entries,makeDefaultConfig,")] +
        script[script.index("function createSceneProgramRuntime("):script.index("const FrameScenePrograms=")])
assert ')PROGRAM"' not in code and "function createSceneProgramPlans(" in code
# Separate literal array entries stay below MSVC's string literal size limit.
chunks = "".join('R"PROGRAM(' + code[i:i+4000] + ')PROGRAM",\n' for i in range(0, len(code), 4000))
chunks = 'static constexpr std::string_view kProgramChunks[] = {\n' + chunks + '};\n'
if not output.exists() or output.read_text(encoding="utf-8") != chunks:
    output.write_text(chunks, encoding="utf-8", newline="\n")
