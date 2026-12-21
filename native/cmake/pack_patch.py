"""Bind the web CAD revolution and sweep math to the Slang descriptor layout."""
from pathlib import Path
import re
import sys

html, directory = map(Path, sys.argv[1:])
wgsl = re.search(r'<script id="frame-fast-patch-wgsl" type="text/plain">(.*?)</script>',
                 html.read_text(encoding="utf-8"), re.S)[1]


def body(name):
    start = wgsl.index("{", wgsl.index("fn " + name + "(")) + 1
    return wgsl[start:wgsl.index("\n}", start)]


def emit(name, code):
    # Slang supports the same inferred let/var declarations. The only
    # adaptation here is types, scalar select and explicit buffer parameters.
    code = code.replace("vec4f(", "float4(").replace("f32(", "float(").replace("mix(", "lerp(")
    code = code.replace("select(", "wgChoose(").replace("bitcast<f32>(", "asfloat(")
    code = code.replace("vec2u(", "uint2(").replace("vec3u(", "uint3(").replace("u32(", "uint(")
    code = code.replace("vec2f(", "float2(").replace("vec3f(", "float3(")
    code = code.replace("var row: vec3f;", "float3 row;").replace("evalParams.", "gPush.")
    code = code.replace("gridStart(", "gridStartSrv(edgeTables, ")
    for fn in ("edgeFraction", "gridTriangle"):
        code = code.replace(fn + "(", fn + "Srv(edgeTables, aliasTasks, ")
    code = re.sub(r"let (\w+) = loadEdgePts\((.*)\);",
                  r"float3 \1[4]; loadEdgePtsSrv(edgeTables, \2, \1);", code)
    code = code.replace("cellEdge(ci,", "cellEdgeSrv(cellDefs, ci,")
    code = code.replace("evalEdgeExact(", "evalEdgeExactSrv(edgeTables, ")
    code = code.replace("arcToBez(", "arcToBezSrv(edgeTables, ")
    path = directory / name
    if not path.exists() or path.read_text(encoding="utf-8") != code:
        path.write_text(code, encoding="utf-8", newline="\n")


directory.mkdir(exist_ok=True, parents=True)
emit("frame_revolution.slang", body("prepareRevolution"))
emit("frame_edge_exact.slang", body("evalEdgeExact"))
quad = body("evalQuadPos")
emit("frame_quad.slang", quad[quad.index("  if (mode == 3u"):quad.index("  if (mode == 2u")])

# Use the same inverse arc lookup and triangular/quad grading as evalAliases and organicEval.
evaluation = body("evalAliases")
grading = evaluation[evaluation.index("    if ((def0.y & 2u)"):evaluation.index("    pos = evalCellPos")]
org_grid_tri = (
    body("gridTriangle")
    .replace("gridStart(", "orgGridStartSrv(cageVerts, cageEdges, ")
    .replace("edgeFraction(", "orgBezierTSrv(cageEdges, edgeCount, ")
)
emit("frame_grid.slang", f"""
inline float3 gridStartSrv(StructuredBuffer<float4> edgeTables, uint pack) {{
{body("gridStart")}
}}
inline float edgeFractionSrv(StructuredBuffer<float4> edgeTables, StructuredBuffer<uint4> aliasTasks,
                             uint pack, float q) {{
{body("edgeFraction")}
}}
inline float2 gridTriangleSrv(StructuredBuffer<float4> edgeTables, StructuredBuffer<uint4> aliasTasks,
                              uint3 edges, float u, float v) {{
{body("gridTriangle")}
}}
inline float2 orgGridTriangleSrv(StructuredBuffer<float4> cageVerts, StructuredBuffer<float4> cageEdges,
                                 uint edgeCount, uint3 edges, float u, float v) {{
{org_grid_tri}
}}
inline float2 gradePatchGrid(StructuredBuffer<float4> edgeTables, StructuredBuffer<uint4> aliasTasks,
                            StructuredBuffer<uint4> cellDefs, uint ci, uint4 def0, float u, float v) {{
    uint sides = def0.x;
    float2 uv = float2(u, v);
{grading}
    return uv;
}}
""")
