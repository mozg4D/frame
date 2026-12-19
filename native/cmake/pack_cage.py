"""Embed the production spline kernel and binary codec without any editor scripts."""
import re
import sys
from pathlib import Path

html, adapter, license_file, out = map(Path, sys.argv[1:])
source = html.read_text(encoding="utf-8")
kernel = re.search(r'<script id="frame-spline-kernel" type="text/plain">(.*?)</script>', source, re.S)[1]
scalar = re.search(r'^function frameCubicNumber\(.*$', source, re.M)[0]
start = source.index("function frameCellLoops(")
end = source.index("\n}", source.index("  return {encode,decode};", start)) + 2
codec = source[start:end]
if "<script" in codec or "</script" in codec:
    raise ValueError("Unexpected script boundary in spline codec")
# Reuse the worker's independent-profile merge, including its cell edge remapping.
worker = re.search(r'<script id="frame-spline-worker" type="text/plain">(.*?)</script>', source, re.S)[1]
begin = worker.index("  const independent = ['extrude', 'lathe'].includes(m.type)")
end = worker.index("  generated = { token:", begin)
generate = "function generateProfiles(K, m) { let result;\n" + worker[begin:end] + "return result; }"
begin = worker.index("function directExtrusions(")
end = worker.index("\n}", begin) + 2
direct = ("function directProfiles(K,inputs,params){\n" + worker[begin:end] +
          "\nreturn directExtrusions(inputs,params); }")
# Share the PWA's data-only planning stage, stopping before WebGPU wire
# buffers and scheduling. Each fragment belongs to the same script.
engine = re.search(r'<script id="frame-native-engine">(.*?)</script>', source, re.S)[1]
def section(begin, end):
    start = engine.index(begin)
    return engine[start:engine.index(end, start)]

topology = "\n".join([
    section("    const fastPatchF32=", "    function cadRefreshKnots("),
    section("    function fastPatchCellIsPlanar(", "    function fastPatchSubdivKey("),
    section("    function packFastPatchControls(", "    function fastPatchPackFlat("),
    section("    function fastPatchClosedOrient(", "    function fastPatchComputeHardEdges("),
    section("    function compileFastPatchTopology(", "      const ringCreases="),
    # Preserve the cell index for DX shading aliases. Only the PWA replaces
    # boundary writers with knot tasks. Both hosts use the same knot table.
    section("      const aliasTasks=new Uint32Array(aliasTasksList.length+", "        for(let j=0;j<aliasTasksList.length;"),
    section("        new Float32Array(aliasTasks.buffer,start*4,knotCount)", "      const allEdgeIds="),
    """      return desktopPatchBuffers(data, cageVertIds, cageEdgeIds, virtualEdges,
        cellDefsList, aliasTasks, aliasCount, renderIndicesList, faceRanges, cageEdgePairs,
        boundaryVertCount, edgeVert, edgeSubdivs, sampleEdgeArc);
    }""",
])
notice = license_file.read_text(encoding="utf-8").replace("*/", "* /")
program = "\n".join(["/* QuickJS-NG\n" + notice + "*/", "(function () {", scalar,
                     kernel, codec, generate, direct, topology, adapter.read_text(encoding="utf-8"), "return createPwaCageAdapter(); })()"])
data = program.encode("utf-8") + bytes(1)
out.parent.mkdir(parents=True, exist_ok=True)
text = "\n".join(",".join(map(str, data[i:i+64])) + "," for i in range(0, len(data), 64))
if not out.exists() or out.read_text(encoding="ascii") != text:
    out.write_text(text, encoding="ascii")
