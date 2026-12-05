import assert from 'node:assert/strict';

// Execute the shipped admission predicate. Do not stub it to false: these CPU
// adapters must follow the same ready/disposed/resource lifetime as the renderer.
export function quadPatchReadyFixture(html) {
  const start = html.indexOf('    function quadPatchReadyMesh(');
  const end = html.indexOf('    function syncQuadPatchDrawFrame(', start);
  assert(start >= 0 && end > start, 'The shipped Quad Patch admission predicate exists');
  return Function(html.slice(start, end) + ';return quadPatchReadyMesh;')();
}
