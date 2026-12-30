"""Reviewed operations and source volumes. A registry entry is never implementation evidence."""
import json
from collections import Counter
from pathlib import Path
import re
import subprocess

from contracts import APP, WEB, locate


# A row names only the algorithm with a single implementation. The surrounding
# command can still have separate publishers, journals or platform decisions.
# Keyed to the checked cross-host call sites in contracts.py and final links in links.py.
DECISIONS = {
    'portable single-root position': 'position',
    'portable affine inverse': 'affineInverse',
    'portable transform math': 'transformEdit',
    'portable transform deltas and object application': 'transformEdit',
    'portable live transform batch': 'transformEdit',
    'portable auto pivot': 'transformEdit',
    'portable object transform history': 'transformEdit',
    'portable object property edits': 'propertyEdits',
    'portable Solo state and effective visibility': 'soloState',
    'portable delete planning and focus recovery': 'deletePlan',
    'portable creation catalog, parameter validation, placement and input admission': 'creationEdit',
    'portable rescale': 'rescale',
    'portable numeric scrub': 'numericScrub',
    'portable numeric expression': 'numericExpression',
    'Evaluated camera horizon': 'cameraOrientation',
    'Point projection': 'pointProjection',
    'portable camera dependencies': 'parentAssignment',
    'portable transfer camera and channel references': 'parentAssignment',
    'portable cursor zoom': 'cursorZoom',
    'portable navigation plane': 'navigationPlane',
    'portable projected chord parameter': 'chordParameter',
    'portable navigation chord hit': 'navigationChord',
    'portable navigation surface priority': 'navigationWinner',
    'portable patch detail': 'patchDetail',
    'portable patch incident ranges': 'patchIncidence',
    'portable patch edge sampling': 'patchSampling',
    'portable patch control origin': 'patchOrigin',
    'portable hardware selection': 'hardwareSelection',
    'portable cubic subdivision': 'splineSplit',
    'portable spline copy plan': 'splineCopy',
    'portable projected spline cut': 'splineCut',
    'portable tangent edits': 'tangentEdit',
    'portable tangent transport': 'tangentCarry',
    'portable oriented boundary check': 'splineBoundary',
    'portable spline cage resolution': 'splineResolver',
    'portable spline quad classification': 'splineClassification',
    'portable spline bevel planning': 'splineOps',
    'portable spline outline planning and inner rings': 'splineOps',
    'portable spline border planning': 'splineOps',
    'portable spline delete planning': 'splineOps',
    'portable spline line-cut planning': 'splineOps',
    'portable patch material remap ranges': 'splineOps',
    'portable mesh edit planning and mask remap': 'meshOps',
    'portable mesh replace validation': 'meshOps',
    'portable object selection and focus': 'selection',
    'portable component selection and mode switching': 'componentSelection',
    'portable component invert and set operations': 'componentSelection',
    'portable edge-key validation and spline loop walk': 'componentSelection',
    'portable connected traversal and click-stack policy': 'componentSelection',
    'portable marquee rect validation and spline marquee filter': 'componentSelection',
    'portable soft selection configuration': 'componentSelection',
    'portable Browser row order': 'rowOrder',
    'portable motion slot restoration': 'rowOrder',
    'portable Browser drop': 'browserDrop',
    'portable Browser copy placement': 'copyEdit',
    'portable duplicate branch plan': 'copyEdit',
    'portable clipboard capture plan': 'copyEdit',
    'portable clipboard paste plan': 'copyEdit',
    'portable convert and cleanup plan': 'convertEdit',
    'portable connect planner': 'convertEdit',
    'portable local origin bake': 'convertEdit',
    'portable owner lifetime': 'parentAssignment',
    'portable author root merge': 'authorMerge',
    'portable outgoing record traversal': 'authorClosure',
    'portable scoped author references': 'scopedRefs',
    'portable Instance pivot cancellation': 'instanceLocal',
    'portable Instance source patch': 'instanceSource',
    'portable Instance binding replay': 'instanceBinding',
    'portable group hierarchy edits': 'ungroup',
    'portable group frame placement': 'hierarchyPlacement',
    'portable generator frame placement': 'hierarchyPlacement',
    'portable parent assignment': 'parentAssignment',
    'portable replica dependencies': 'replicaLinks',
    'portable relative frames and occurrence paths': 'replicaEval',
    'portable generator consumption and dirty replica closure': 'replicaEval',
    'portable replica occurrence graph and Cloner/Symmetry evaluation': 'replicaEval',
    'portable replica diagnostics and linked-file status contract': 'replicaEval',
    'portable command input validation': 'commandValidation',
    'portable admission and transaction policy': 'commands',
    'portable batch reference binding': 'commands',
    'portable polygon crease cosine': 'creaseCosine',
    'portable Curves dependency plot': 'curvePlot',
    'portable Curves value bounds': 'curveBounds',
    'portable animation segment sampling': 'animationSegment',
    'portable timeline seek and Morph Edit isolation': 'animEdit',
    'portable keyframe planning, de Casteljau insert and PSR composition': 'animEdit',
    'portable spatial tangent editing': 'animEdit',
    'portable timed graph evaluation': 'animEdit',
    'portable Curves axis normalization and view planning': 'animEdit',
    'portable Morph validation, planning and pose track sync': 'morphEdit',
    'portable Morph skeleton track planning': 'morphEdit',
    'portable spline physics planning and topology': 'physicsEdit',
    'portable mesh clearance': 'meshClearance',
    'portable STL records': 'meshRecords',
    'portable Patch UV statistics': 'meshRecords',
    'portable material validation and texture edits': 'materialEdit',
    'portable material shelf and inheritance': 'materialEdit',
    'portable patch surfaces and material diagnostics': 'materialEdit',
    'portable appearance report': 'materialEdit',
    'portable UV edit planning and template colors': 'uvEdit',
    'portable normal-map range and settings': 'materialEdit',
    'portable stock audit': 'stockAudit',
    'portable Radiance decoder': 'radiance',
    'portable fields contract': 'fieldsContract',
    'portable field validation': 'fieldsContract',
    'portable numeric parameter validation': 'fieldsContract',
    'portable authorData contract': 'authorContract',
    'portable author reference status': 'authorContract',
    'portable document reservation admission': 'authorLedger',
    'portable Scene Doc literal search': 'docSearch',
    'portable Scene Doc replacement guard': 'docEdit',
    'portable Scene Doc reference scanner': 'docRefs',
    'portable Scene Doc reference status': 'docStatus',
    'portable FrameValue wire rules': 'valueWire',
    'portable transaction journal': 'transactionJournal',
    'portable history retention': 'historyCut',
    'portable compact history payloads': 'historyEdit',
    'portable history budget ledger': 'historyEdit',
    'portable batch path compilation and rollback': 'historyEdit',
    'portable Scene Doc append policy': 'docAppend',
}
COMMON = {'CORE', 'GEOMETRY', 'SCENE', 'IO', 'PORTABLE_EDITOR'}

# Do not extrapolate a component verdict to the command. Track residual owners.
PARTIAL = {
    'scene.duplicate': 'host copy payload installation and history',
    'Spline control drag': 'host input, mesh updates and settlement',
    'Spline surfaces': 'host patch scheduling and material publication',
    'animation.seek': 'host timeline mutation and evaluation order',
    'animation.trajectory': 'host motion path assembly and key selection',
    'animation.sampleTransforms': 'host timed graph bindings and legacy desktop reply',
    'render.start': 'host environment selection and texture publication',
    'render.export': 'host environment selection and texture publication',
    'measure.gap': 'host surface collection',
    'stock.audit': 'host stock cage extraction',
    'geometry.bevel': 'separate host bevel commit and component selection history',
    'spline.outline': 'separate host outline worker/async commit and history',
    'spline.border': 'separate host cage write and history',
    'mesh.edit': 'separate host mesh GPU publication and history',
    'mesh.replace': 'separate host mesh GPU publication and history',
    'curves.inspect': 'host axis choices, Time mode and rendering',
    'api.batch': 'host result traversal, command execution and payload replay',
    'Cursor zoom': 'host input, depth sampling and publication',
    'Spline Split': 'host reference binding and history',
    'Spline copy': 'host spline identity allocation and history',
    'spline.lineCut': 'host cut visibility and publication',
    'spline.tangents': 'host tangent selection and publication',
    'spline.delete': 'separate selection mapping, topology publication and history',
    'view.set': 'host camera installation, scheduling and renderer resource publication',
    'authorData.inspect': 'host reference availability',
    'docs.inspect': 'live reference lookup and host diagnostics',
    'docs.search': 'text access, version tokens and match result assembly',
    'docs.replace': 'host document versions and publication',
    'authorData.replace': 'host author publication and replay',
    'fields.write': 'host field classification and publication',
    'fields.read': 'host descriptor construction',
    'fields.list': 'host descriptor construction',
    'fields.readBatch': 'host descriptor construction',
    'scene.group': 'group payloads and host restoration',
    'edit.history': 'host inverse payloads and resource accounting',
    'edit.copy': 'separate geometry capture and clipboard storage',
    'edit.paste': 'separate owner restoration and resource installation',
    'scene.merge': 'separate geometry, material and document publication',
    'scene.export': 'separate scene dependency discovery and HASH assembly',
    'uv.inspect': 'host UV storage access and separate desktop polygon diagnostics',
    'scene.create': 'separate constructors, reference lookup and installation',
    'scene.update': 'separate parameter writers, asset resolution and mixed history',
    'scene.delete': 'separate geometry/material snapshots and host history payloads',
    'scene.convert': 'separate Instance materialization and generator conversion',
    'scene.connect': 'separate editable conversion, grouping and resource lifetimes',
    'selection.invert': 'separate GPU mesh bitset XOR and canonical mesh selection sync',
    'selection.loop': 'separate mesh readback and live overlay highlight',
    'selection.pick': 'separate GPU depth/hit sampling and viewport projection',
    'selection.rectangle': 'separate GPU marquee readback and viewport projection',
    'material.create': 'separate host material store, shelf UI and history',
    'material.rename': 'separate host material store and history',
    'material.texture': 'separate host GPU texture decode, upload and history',
    'material.assign': 'separate host tag/mask GPU publication and history',
    'material.remove': 'separate host tag/mask cleanup and history',
    'material.surfaces': 'separate host named-surface map mutation and history',
    'diagnostics.materials': 'separate host object and tag collection',
    'diagnostics.appearance': 'separate host GPU UV/mask buffer readback',
    'uv.set': 'separate host UV buffer write and history',
    'uv.unwrap': 'separate host UV buffer write and Morph remap',
    'uv.transform': 'separate host UV buffer write and history',
    'uv.renderTemplate': 'separate host PNG encoder and UV buffer readback',
    'diagnostics.replicas': 'separate host scene occurrence gathering and linked-file cache',
    'instance.files': 'separate host file-watcher handles and filesystem mount grants',
    'animation.key': 'separate host track store publication and Undo/Redo journal adapter',
    'animation.tangent': 'separate host track store publication and Undo/Redo journal adapter',
    'curves.view': 'separate host Curves panel layout and canvas presentation',
    'morph.edit': 'separate host Morph tag store, GPU deform and Undo/Redo adapter',
    'morph.importSkeleton': 'separate host glTF skin loader and mesh creation adapter',
    'physics.configure': 'separate host physics tag storage and Undo/Redo adapter',
    'physics.setMasses': 'separate host physics tag storage and Undo/Redo adapter',
    'physics.step': 'separate host physics solver loop and GPU cage upload',
}

# Keep proof of retired branches independent of an unchanged command name.
RETIRED = [
    ('U6a', WEB, 'function frameFreezeAxis(t,axis){const fs=frameSortedFrames', 'JS-only Bezier axis handle freeze loop superseded by anim_edit::freezeAxisHandles'),
    ('U6a', WEB, 'const p=frameSegmentControl(t,fs,i,axis),u=frameBezierTime', 'JS-only de Casteljau curve key insertion superseded by anim_edit::insertKeyDeCasteljau'),
    ('U6a', WEB, 'const R=FM.rigid(m),U=FM.mul(FM.transpose3', 'JS-only shear-preserving PSR animation composer superseded by anim_edit::applyPsrToLocalMm'),
    ('U6a', WEB, 'let bestA=-1,bestB=-1,bestArea=1e-12;', 'JS-only physics 2-ring bend and starPair topology builder superseded by physics_edit::buildPhysicsTopology'),
    ('U6a', WEB, 'const maxSteps = Math.min(600,', 'JS-only physics timeline scrub integration loop violating PhysicsClockAction contract'),
    ('U6a', 'native/src/editor/command_bus.cpp', 'physTagConfigEqual', 'Desktop-only physics config comparator superseded by physics_edit::planPhysicsConfigure'),
    ('U6a', 'native/src/ui/editor_ui_fields.cpp', 'curvesAxisIdx_[i] % n', 'Desktop-only Curves modulo axis indexer superseded by anim_edit::normalizeDepAxes'),
    ('U6a', 'native/src/scene/morph_physics.cpp', 'const f64 dot = (d1.x * d2.x + d1.y * d2.y + d1.z * d2.z)', 'Desktop-only inline physics 2-ring bend topology loop superseded by physics_edit::buildPhysicsTopology'),
    ('U4o', WEB, 'function innerOutline(', 'JS-only spline outline inner ring builder superseded by spline_outline_cage::connectOutlineInnerRings'),
    ('U4o', WEB, 'function copySplineEdges(', 'JS-only spline copy/extrude topology loop superseded by spline_authoring::applySplineCopyOrExtrude'),
    ('U4o', WEB, 'nodes=nodes.filter(q=>q!==n);window.frameEngine.removeSpline(n.nativeHash);', 'Direct JS last-segment spline owner deletion bypassing Target freeze and Solo cleanup'),
    ('U4o', WEB, 'sumSheetArea += rep.sheetAreaMm2', 'JS-only stock.audit multi-sheet summary aggregation superseded by stock_audit::auditStockBatch'),
    ('U4o', 'native/src/editor/frame_ai_views.cpp', 'sumSheetArea += rep.sheetAreaMm2', 'Desktop-only stock.audit multi-sheet summary aggregation superseded by stock_audit::auditStockBatch'),
    ('U4o', 'native/src/geometry/spline_edit.cpp', 'static u32 appendSplineCopies(', 'Duplicate desktop spline copy/extrude implementation superseded by spline_authoring::applySplineCopyOrExtrude'),
    ('U4o', 'native/src/geometry/spline_edit.cpp', 'if (connectRings && !newSegs.empty())', 'Duplicate desktop spline outline inner-ring builder superseded by spline_outline_cage::connectOutlineInnerRings'),
    ('U4o', 'native/src/editor/selection_tools.cpp', 'Mat4d::inverseAffine(transform)', 'Unbalanced desktop spline line-cut inverseAffine superseded by balanced Mat4d::tryInverseAffine'),
    ('U4o', 'native/src/editor/frame_ai_editing.cpp', 'offset-analytic-cubic-r48', 'Hardcoded desktop spline.outline placeholder report superseded by real spline_outline_cage::applySplineOutline stats'),
    ('U4n', WEB, 'const from=new Map(),seen=new Set();let current=source,matrix=FM.I(),constrained=false;', 'Independent JS objectRelativeFrame LCA walker superseded by replica::objectRelativeFrame'),
    ('U4n', WEB, 'const columns=axes.map((_,i)=>FM.cross(axes[(i+1)%3],axes[(i+2)%3]));', 'Unscaled JS surfaceAreaMeasure cofactor susceptible to 1e160 overflow superseded by replica::computeSurfaceCofactorMeasure'),
    ('U4n', WEB, 'cancel[12]=-(W[0]*px+W[4]*py+W[8]*pz);', 'Inline JS Cloner family pivot-cancellation matrix superseded by replica::evaluateReplicaGraph'),
    ('U4n', 'native/src/scene/scene_instances.cpp', 'for (const [tRaw, tp] : targetParams_) {', 'O(T) per-step Target scan inside desktop objectRelativeFrame superseded by O(1) constrainedPoseCache_ and replica::objectRelativeFrame'),
    ('U4n', 'native/src/scene/scene_instances.cpp', 'invTargetWorld = frame::Mat4d::inverseAffine(targetWorld);', 'Unbalanced desktop Cloner inverseAffine superseded by balanced Mat4d::tryInverseAffine'),
    ('U4n', 'native/src/scene/scene_evaluation.cpp', 'if (updatedCount > 0 && hasActiveGenerators()) fullGpuUploadPending_ = true;', 'Unconditional full desktop replica rebuild on unrelated plain-mesh moves superseded by replica::computeDirtyReplicaClosure'),
    ('U4n', 'native/wasm/wasm_web_accel_api.cpp', 'const Mat4d inverse = Mat4d::inverseAffine(scene.worldTransforms()[scene.toDense(id)]);', 'Unbalanced WASM scene inverseAffine superseded by balanced Mat4d::tryInverseAffine'),
    ('U5a', 'native/wasm/wasm_web_accel_api.cpp', 'frame_wasm_material_texture(', 'Legacy texture-only WASM export superseded by frame_wasm_material_validate_v1'),
    ('U5a', 'native/wasm/wasm_web_accel_api.cpp', 'frame_wasm_material_aliases(', 'Legacy alias-only WASM export superseded by frame_wasm_material_shelf_plan_v1'),
    ('U5a', 'native/src/editor/frame_ai_values.cpp', 'static const u32 k[64] = {', 'Duplicate desktop SHA-256 table superseded by material::sha256Hex'),
    ('U5a', 'native/src/editor/command_bus.cpp', 'static u32 resolveMaterialRef(', 'Desktop-only command_bus material token lookup superseded by material::resolveMaterialToken'),
    ('U5a', 'native/src/scene/scene_properties.cpp', 'static std::string unqualifiedKey(', 'Desktop-only patch cell key prefix stripper superseded by material::stripPatchCellKeyPrefix'),
    ('U5a', 'native/src/editor/frame_ai_animation.cpp', 'static bool templateColor(', 'Desktop-only UV template color parser superseded by uv::parseCssColorRgba8'),
    ('U5a', WEB, 'function analyze(image,mode){', 'JS-only normal-map quantile analyzer superseded by normal_map::analyzeQuantileRange'),
    ('U5a', WEB, 'function canonicalPatchCellKey(edges){', 'JS-only canonical patch cell key builder superseded by material::canonicalPatchCellKey'),
    ('U5a', WEB, 'function stripPatchCellKeyPrefix(key){', 'JS-only patch cell key prefix stripper superseded by material::stripPatchCellKeyPrefix'),
    ('U5a', WEB, 'function patchCellIndex(layout){', 'JS-only patch cell index map superseded by material::PatchCellIndex'),
    ('U5a', WEB, 'function resolvePatchTagCells(n, layout, tag){', 'JS-only patch tag cell resolver superseded by material::resolveTagCells'),
    ('U5a', WEB, "kind: 'missing-cell-key'", 'JS-only material diagnostics loop superseded by material::diagnoseMaterials'),
    ('U5a', WEB, 'function resolvePatchCellsArg(n, layout, cellsArg){', 'JS-only material.assign/surfaces cells validator superseded by material::resolveCellsArgument'),
    ('U4m', 'native/src/editor/frame_ai_editing.cpp', 'void applyHits(', 'Desktop-only string hit merger superseded by comp_sel::mergeOrderedStrings'),
    ('U4m', 'native/src/editor/frame_ai_editing.cpp', 'const long vA = std::strtol(edgeA.c_str()', 'Loose strtol mesh edge-key parser superseded by comp_sel::parseMeshEdgeKey'),
    ('U4m', 'native/src/editor/frame_ai_tools.cpp', 'if (!ok && ck.rfind("h:", 0) == 0)', 'Desktop-only find(\':\', 2) spline handle parser superseded by comp_sel::validateSplineSelectionBatch'),
    ('U4m', 'native/src/app_frame/main.cpp', 'if (inc.size() == 2u)', 'Desktop degree-2-only spline loop walk superseded by comp_sel::walkSplineLoop'),
    ('U4m', 'native/src/app_frame/main.cpp', 'if (ek == EntityKind::Light || ek == EntityKind::Camera || ek == EntityKind::Target)', 'Desktop object marquee helper-inclusion branch violating PWA marquee contract'),
    ('U4m', WEB, '/^free:.+:(in|out)$/.test(k)', 'Inline JS scene.select spline token regex loop superseded by FrameWasmCore.validateComponentSelect'),
    ('U4m', WEB, 'const a=+s.slice(0,sep),b=+s.slice(sep+1);', 'Loose JS parseEdgePair unary-plus parser superseded by frame_wasm_comp_set_op_v1'),
    ('U4m', WEB, 'if (!next || candidates.length > 1 && next.score > -.7071 || chosen.has(next.id))', 'Inline JS FrameSpline.loopAt cosine walk superseded by globalThis.frameWasm.splineLoop'),
    ('U4m', WEB, 'const out = new Set(operation === \'replace\' ? [] : base);', 'Inline JS frameMergeSelection loop superseded by globalThis.frameWasm.mergeSelectionKeys'),
    ('U4l', 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_journal_v1(', 'Legacy float64 journal ABI superseded by JournalLedger frame_wasm_journal_v2'),
    ('U4l', 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_batch_plan_v3(', 'In-place batch validator ABI superseded by compiled-path frame_wasm_batch_plan_v4'),
    ('U4l', WEB, 'function frameShapeSnapshot(', 'Reverse-only JS shapeEdit snapshot encoder superseded by bidirectional FHB1 ParamDelta'),
    ('U4l', WEB, 'function frameRestoreShapes(', 'Legacy JS shapeEdit restore helper superseded by framePublishHistoryBatch'),
    ('U4l', 'native/src/editor/frame_ai_bridge.cpp', 'const FrameValue* replyPath(', 'Hand-rolled desktop batch path splitter superseded by BatchSymbols::compilePath and resolveCompiledPath'),
    ('U4l', 'native/src/editor/command_bus.cpp', 'HistoryCustomOp selection{};', 'Desktop commitCreationWithSelection untyped closure superseded by history::SelectionEdit'),
    ('U4l', 'native/src/scene/scene_store.cpp', 'HistoryCustomOp selOp{};', 'Desktop createEntityWithUndo selection closure superseded by history::SelectionEdit'),
    ('U4l', 'native/src/scene/scene_store.cpp', 'HistoryCustomOp order{};', 'Desktop refreshLastCreateUndoSnapshot sibling-order closure superseded by history::RowOrderEdit'),
    ('U4l', 'native/src/scene/scene_store.cpp', 'HistoryCustomOp visOp{};', 'Desktop texture card visibility HistoryCustomOp closures superseded by history::MaterialDeltaEdit'),
    ('U4l', 'native/src/scene/scene_hierarchy.cpp', 'HistoryCustomOp pruneOp{};', 'Desktop deleteEntitiesWithUndo material-prune closure superseded by HistoryMaterialPruneOp'),
    ('U4l', 'native/src/editor/frame_ai_views.cpp', 'HistoryCustomOp operation{};', 'Desktop plugins.create untyped closure superseded by HistoryEntityCreateOp and history::SelectionEdit'),
    ('U4k', 'native/src/app_frame/main.cpp', 'cmdBus.registerCommand({"scene.convert",', 'Shadowed desktop scene.convert registration duplicating core command'),
    ('U4k', 'native/src/app_frame/main.cpp', 'auto bakeQuadPatch = [&](', 'Legacy GUID-destroying desktop QuadPatch bake handler'),
    ('U4k', WEB, 'if (!Number.isFinite(det) || Math.abs(det) < 1e-24) throw Error(', 'Inline JS connectObjectsNow inv12 with arbitrary 1e-24 cutoff'),
    ('U4k', 'native/src/scene/scene_hierarchy.cpp', 'std::unordered_set<u32> keepExternalConsumed;', 'Duplicated inline external-ref scan in desktop bakeGeneratorToEntities'),
    ('U4k', 'native/src/editor/frame_ai_tools.cpp', 'std::unordered_set<Guid128, Guid128Hash> externallyRefSplines;', 'Duplicated inline external-ref scan in desktop scene.connect splines'),
    ('U4k', 'native/src/editor/frame_ai_tools.cpp', 'std::unordered_set<Guid128, Guid128Hash> externallyReferenced;', 'Duplicated inline external-ref scan in desktop scene.connect meshes'),
    ('U4j', 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_duplicate_rows_v1(', 'Legacy row-only duplicate WASM export superseded by frame_wasm_copy_plan_v1'),
    ('U4j', 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_copy_rows_v1(', 'Legacy row-only copy drop WASM export superseded by frame_wasm_copy_plan_v1'),
    ('U4j', WEB, 'function unitePasteParent(){', 'JS-only Unite auto-paste parent walker superseded by copy_edit::resolveUnitePasteParent'),
    ('U4j', 'native/src/editor/command_bus.cpp', 'if (!clipboard->copySelected(scene)) return {false, "Nothing selected to copy"};', 'Desktop-only empty edit.copy error diverging from non-destructive no-op contract'),
    ('U4j', 'native/src/editor/command_bus.cpp', 'if (!clipboard || clipboard->empty()) return {false, "Clipboard is empty"};', 'Desktop-only empty edit.paste error diverging from non-destructive no-op contract'),
    ('U4j', 'native/src/scene/scene_store.cpp', 'EntityId unitePasteTarget = EntityId::invalid();', 'Desktop-only Unite paste parenting and cycle walker superseded by copy_edit::planPaste'),
    ('U4i', 'native/src/editor/frame_ai_values.cpp', 'bool validateCanonicalParams(', 'Desktop-only canonical parameter validator duplicating fields and domain rules'),
    ('U4i', 'native/src/editor/frame_ai_values.cpp', 'static const fields::NativeParamSpec* sceneParam(', 'Desktop-only scene parameter key alias table'),
    ('U4i', 'native/src/editor/frame_ai_tools.cpp', 'bool validateTubeParams(', 'Desktop-only Tube diameter invariant validator'),
    ('U4i', 'native/src/editor/frame_ai_tools.cpp', 'auto validateHardwareParams =', 'Desktop-only hardware family/size/length validator lambda'),
    ('U4i', 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_infinite_light_v1(', 'Single-purpose infinite light WASM export superseded by planCreationPlacement'),
    ('U4i', WEB, "if (type === 'cloner') n.params.type = 'matrix';", 'Ad-hoc JS creation default override for Cloner/Sweep/Render'),
    ('U4h', WEB, 'let frameSoloIds=null;', 'Pre-expanded JS Solo node-ID snapshot set'),
    ('U4h', WEB, 'frameSoloIds=new Set(nodes.filter((_,i)=>mask[i]&8).map(n=>n.id));', 'Static descendant snapshot on Solo enable'),
    ('U4h', 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_visibility_v1(', 'Legacy visibility-only WASM export without SoloState'),
    ('U4h', 'native/src/scene/scene_store.hpp', 'std::unordered_set<Guid128, Guid128Hash>    isolatedEntityGuids_;', 'Desktop-only isolated GUID hash set'),
    ('U4h', 'native/src/scene/scene_hierarchy.cpp', 'if (selectedCount_ > 0 && selectedCount_ <= 4096u)', 'Desktop 4096-capped untyped delete selection HistoryCustomOp'),
    ('U4h', 'native/src/editor/frame_ai_tools.cpp', 'if (targets.empty()) return {false, "No entities to delete"};', 'Desktop empty scene.delete rejection'),
    ('U4h', 'native/src/scene/scene_store.cpp', 'if (freezeTargetOwner && !historyReplay_ && (flags_[slot] & kEntityEnabled) != 0)', 'Desktop legacy un-pivoted Target freeze in destroyEntity'),
    ('U4g', WEB, 'function frameSnapshotsEqual(', 'Whole-scene JS transform snapshot equality loop'),
    ('U4g', WEB, 'const applyStretch = (m, axis, k, pivot) => {', 'Independent JS affine stretch math'),
    ('U4g', WEB, 'const rigid = a => {', 'Independent JS polar decomposition loop'),
    ('U4g', WEB, 'let delta = FM.I(), stretchMeta = null, postDelta = FM.I();', 'Independent JS transform.apply delta builder'),
    ('U4g', WEB, 'const stagedWorld=new Map(),stagedLocal=new Map();', 'Independent JS transform.setLiveBatch planner'),
    ('U4g', 'native/src/editor/frame_ai_editing.cpp', 'auto descendantsWorldFinite =', 'Desktop-only descendant finiteness helper'),
    ('U4g', 'native/src/ui/editor_ui_helpers.cpp', 'f64 clampDisplayZero(', 'Desktop-only display-zero floor helper'),
    ('U4g', 'native/src/core/math.hpp', 'if (!std::isfinite(det) || std::abs(det) < 1e-100) break;', 'Arbitrary polar decomposition determinant cutoff'),
    ('U4f', WEB, 'function framePropertySnapshot(', 'Reverse-only JS property snapshot encoder'),
    ('U4f', 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_properties_v1(', 'Mask-only property projection ABI'),
    ('U4f', 'native/src/editor/selection.hpp', 'void projectProperties(', 'Header-only property projection stub'),
    ('U4f', 'native/src/scene/scene_history.cpp', 'case EntityMetaField::Enabled:', 'Side-effect desktop Enabled history replay'),
    ('U4f', 'native/src/editor/frame_ai_collaboration.cpp', 'if (b.touchedName) targetScene.setName(', 'Custom-closure desktop fields metadata replay'),
    ('U4f', 'native/src/scene/scene_properties.cpp', 'std::unordered_set<u32> cameras;', 'Desktop-only property paint deduplication loop'),
    ('U4e', 'native/src/core/math.hpp', 'if (!std::isfinite(det) || std::abs(det) < 1e-100) return false;', 'Arbitrary native affine determinant threshold'),
    ('U4e', 'native/src/editor/frame_ai_editing.cpp', 'std::abs(delta.determinant3x3()) < 1e-24', 'Desktop transform determinant cutoff'),
    ('U4e', WEB, 'invDet = invS / d', 'Independent JavaScript affine inverse'),
    ('U4e', 'native/src/editor/numeric_scrub.cpp', 'f64 numericPrecision12(', 'Precision-12 scrub truncation'),
    ('U4e', 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_numeric_scrub_step_v1(', 'Legacy 32-byte numeric scrub ABI'),
    ('U4b', WEB, 'inputs.map(child => prepareParentChange(child,', 'One WASM parent solve per generator input'),
    ('U4b', 'native/src/editor/scene_creation.cpp', 'd.local = scene.computeLiveWorldTransform(first)', 'Boolean origin inherited from the first operand'),
    ('U4b', 'native/src/app_frame/main.cpp', 'appendValidatedSurfaceArgs', 'Second desktop Scene Control argument encoder'),
    ('U3bh', 'native/src/editor/command_bus.cpp', 'Parse optional analytic colliders JSON array', 'Physics collider command string scanning'),
    ('U3bh', 'native/src/editor/command_bus.cpp', 'Unterminated key in material.create params', 'Material command parameter text reader'),
    ('U3bh', 'native/src/app_frame/main.cpp', 'editor::CommandBus::getArg<std::string>(args, "points")', 'Two Windows point list parsers'),
    ('U3bh', 'native/src/app_frame/main.cpp', 'const auto* aRaw = editor::CommandBus::getArg<std::string>(args, "args")', 'Windows preformatted program arguments'),
    ('U3bh', WEB, 'function requestData(value,seen=new Set()', 'Sorted collaboration request clone'),
    ('U3bh', WEB, 'new TextEncoder().encode(JSON.stringify(result)).length>byteLimit', 'Program result string and UTF-8 buffer for sizing'),
    ('U4b', WEB, 'JSON.stringify(n.tags)', 'Temporary recognition appearance equality through JSON'),
    ('U4b', WEB, 'JSON.stringify([primaryVersion,', 'Internal linked-file version key through JSON'),
    ('U4b', WEB, 'authoring.pluginRecords.length > 64', 'Fixed plugin record count during HASH decode'),
    ('U4b', APP, 'scene.setSavedDisplayUnit(static_cast<u8>(editorUi.displayUnit()))', 'Overriding HASH units from a second UI state'),
    ('U3bh', WEB, 'const value = JSON.stringify(payload);', 'Collaboration receipt serialization for sizing'),
    ('U3bh', 'native/src/editor/frame_ai_json.hpp', 'struct JsonVal {', 'Separate external input DOM'),
    ('U3bh', 'native/src/editor/frame_ai_bridge.cpp', 'std::string jsonSerialize(const JsonVal& v)', 'Structured command argument text transport'),
    ('U3bh', 'native/src/editor/frame_ai_internal.hpp', 'struct SimpleJson {', 'Second command value tree and parser'),
    ('U3bh', 'native/src/editor/frame_ai_internal.hpp', 'struct MiniJson {', 'Third command value tree and parser'),
    ('U3bh', 'native/src/editor/frame_ai_tools.cpp', 'const std::string response = executeFrameAiJson(', 'Internal batch protocol reentry'),
    ('U3bh', 'native/src/editor/frame_ai_collaboration.cpp', 'executeFrameAiJson(call, bus, scene, &status)', 'Attributed protocol reentry'),
    ('U3bh', 'native/src/editor/frame_ai_collaboration.cpp', 'canonicalizeJsonText(argsJson)', 'Text request key normalization'),
    ('U3bh', 'native/src/editor/frame_ai_bridge.cpp', 'std::string targetJson;', 'Serialized activity target hints'),
    ('U3bh', 'native/src/editor/frame_ai_internal.hpp', 'std::string extraJson;', 'Preformatted activity event storage'),
    ('U3bg', WEB, 'n.reduce((e,t)=>Math.abs(t-(r||20))', 'Independent bolt length selection and tie order'),
    ('U3bg', 'native/src/geometry/frame_parametric.cpp', 'std::string hardwareCatalogueJson(', 'Hardware table JSON writer'),
    ('U3bg', 'native/src/geometry/normal_map_kernel.cpp', 'std::string presetsJson(', 'Normal map preset JSON writer'),
    ('U3bg', 'native/src/editor/fields_contract.cpp', 'std::string nativeFieldOptionsJson(', 'Field option JSON writer'),
    ('U3bg', 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_field_native_options_v1(', 'Serialized field definition export'),
    ('U3bg', 'native/wasm/wasm_web_accel_api.cpp', 'frame_wasm_hardware_catalog_json(', 'Serialized hardware catalogue export'),
    ('U3bg', 'native/wasm/wasm_web_accel_api.cpp', 'frame_wasm_normal_map_presets_json(', 'Serialized normal map preset export'),
    ('U3bg', 'native/wasm/wasm_web_accel_api.cpp', 'void appendJsonEscaped(', 'OBJ names and material range JSON'),
    ('U3bg', 'native/wasm/wasm_boolean_api.cpp', 'std::string buildReportJson(', 'Boolean report JSON assembly'),
    ('U3bg', 'native/src/editor/frame_ai_views.cpp', 'executeFrameAiJson(request, bus, scene)', 'Plugin command recursive protocol entry'),
    ('U3bg', 'native/src/editor/frame_ai_views.cpp', 'parseMiniJsonValue(result.message, diagnostic)', 'Plugin handler reply reparse'),
    ('U3bg', 'native/src/editor/plugin_host.cpp', 'CommandResult PluginHost::invokeCommand(', 'Duplicate native plugin command path'),
    ('U3bf', WEB, 'const editorOperations=', 'Independent Web operation ID subset'),
    ('U3bf', WEB, 'const commandInputs=', 'Second Web input registry'),
    ('U3bf', WEB, 'const editorCommands=', 'Independent browser command metadata'),
    ('U3bf', WEB, 'const dataTool=(name,description,schema,readOnly,run)', 'Parallel authoring-tool registration path'),
    ('U3bf', WEB, "function validate(s,v,path='arguments',deferRefs=false)", 'JavaScript built-in argument validator'),
    ('U3bf', WEB, 'JSON.parse(canvas.dataset.', 'Selection replies recovered from the diagnostic DOM'),
    ('U3bf', WEB, 'canvas.dataset.camera=JSON.stringify(', 'Per-frame camera serialization'),
    ('U3bf', WEB, 'canvas.dataset.gpuPasses = JSON.stringify(', 'Unconditional render pass reports'),
    ('U3bf', 'native/src/editor/command_service.hpp', 'CoordinationSpec coordinationRegistry[]', 'Detached-command schema table'),
    ('U3bf', 'native/src/editor/command_service.hpp', 'CommandSpec commandRegistry[]', 'Partial service registry and linear scan'),
    ('U3bf', 'native/src/editor/command_service.cpp', 'constexpr std::string_view pending =', 'Atomic admission by searching command names'),
    ('U3bf', 'native/src/editor/frame_ai_bridge.cpp', 'bool validateInput(const JsonVal& schema', 'Desktop JSON schema interpreter'),
    ('U3bf', 'native/src/editor/frame_ai_bridge.cpp', 'const JsonVal& inputSchema(Operation op)', 'Lazy schema parsing and protocol DOM retention'),
    ('U3bf', 'native/src/editor/command_validation.hpp', 'JsonParser', 'Runtime JSON catalogue decoding in validation'),
    ('U3bf', 'native/src/editor/command_catalog.cpp', 'R"json(', 'Serialized schemas in the portable catalogue'),
    ('U3be', WEB, 'function historySchedule(back){', 'Browser arbitration over three independent payload stacks'),
    ('U3be', WEB, 'const frameAtomicGroups=new Map();', 'Web transaction membership map and periodic sweep'),
    ('U3be', WEB, 'let atomicGroupCounter = 0;', 'Browser batch identity allocator'),
    ('U3be', WEB, 'sequence=++transformSequence', 'Browser serial allocator for committed transforms'),
    ('U3be', WEB, 'sequence: ++transformSequence', 'Speculative serials for uncommitted geometry and readbacks'),
    ('U3be', WEB, 'historyOrder(back,records,ui,metadata){', 'Browser sorting request and per-replay WASM allocations'),
    ('U3be', WEB, "for(const seq of back?frameUIUndoSequence:frameUIRedoSequence)add(seq,'UI');", 'Browser status scan over stored payloads'),
    ('U3be', 'native/src/scene/scene_store.hpp', 'std::vector<HistoryEntry> undoStack_;', 'Desktop-owned Undo entry stack'),
    ('U3be', 'native/src/scene/scene_store.hpp', 'std::vector<HistoryEntry> redoStack_;', 'Desktop-owned Redo entry stack'),
    ('U3be', 'native/src/scene/scene_history.cpp', 'if (entry.seq == 0u) entry.seq = nextHistorySeq_++;', 'Desktop-only serial issuance'),
    ('U3be', 'native/src/scene/scene_history.cpp', 'auto& from = isUndo ? undoStack_ : redoStack_;', 'Desktop-only branch dispatch'),
    ('U3be', 'native/src/editor/command_service.cpp', 'bool indexHistory(', 'Replay reconstruction by merging sparse host lists'),
    ('U3be', 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_history_order_v1(', 'Legacy sparse history sort export'),
    ('U3bd', WEB, 'if(!reserveArchiveBytes(bytes))action.held=[...action.created];', 'Second GPU copy readback path after archive admission'),
    ('U3bd', 'native/src/scene/scene_history.cpp', 'item.stashedMeshTriMats = cm.triMaterialIds;', 'Unreachable second desktop mesh snapshot during transfer'),
    ('U3bd', 'native/src/scene/scene_history.cpp', '&stack.back() == protectedTail', 'Tail pointer invalidated by stack compaction'),
    ('U3bd', WEB, 'const minKeep = stack === redoStack ? 1 : 0;', 'Single UI slot protection for a grouped inverse'),
    ('U3bd', WEB, 'while(undoStack.length>frameHistoryBudget.steps)evict(undoStack,frameUIUndoSequence)', 'Web-only UI history step retirement'),
    ('U3bd', 'native/src/scene/scene_history.cpp', 'auto trimStepCap = [&](std::vector<HistoryEntry>& stack)', 'Separate desktop branch step trim'),
    ('U3bd', 'native/src/scene/scene_history.cpp', 'if (evictableCount(undoStack_) > 0u)', 'Desktop-only branch priority'),
    ('U3bc', WEB, "status: !rows[i+3] ? 'invalid' : !count ? 'missing'", 'Separate web documentation status decision'),
    ('U3bc', 'native/src/editor/frame_ai_views.cpp', 'const auto* status = !ref.id ? "invalid"', 'Separate desktop documentation status decision'),
    ('U3bc', 'native/src/editor/frame_ai_views.cpp', 'hash::fromUtf16(doc::Text(text).subspan(', 'Per-reference transcoding in desktop inspection'),
    ('U3bc', 'native/src/scene/scene_data.hpp', 'auto units = hash::utf16Units(incoming)', 'Full incoming document conversion for merge'),
    ('U3bc', 'native/src/editor/frame_ai_bridge.cpp', 'auto hexUnit = [&](u32& value)', 'Editor-only JSON escape decoder'),
    ('U3bc', 'native/src/editor/frame_ai_values.cpp', 'if (lo < 0xDC00u || lo > 0xDFFFu)', 'Separate strict argument escape decoder'),
    ('U3bb', WEB, "return { status: matches.length ? 'ambiguous-owner' : 'missing-owner'", 'Browser-only author reference priority'),
    ('U3bb', 'native/src/editor/frame_ai_bridge.cpp', 'std::string jsonEscape(std::string_view s)', 'Duplicate escape loop in desktop requests'),
    ('U3bb', 'native/src/editor/frame_ai_values.cpp', 'const auto item = frameValueJson(', 'Recursive string creation per author or plugin JSON item'),
    ('U3bb', 'native/src/editor/frame_ai_collaboration.cpp', 'author::readAuthorRefs(*r, refsVal)', 'Second ordered traversal and reference decode during inspection'),
    ('U3bb', 'native/src/editor/frame_ai_tools.cpp', 'result.message += describeEntity(', 'Temporary entity reply per returned root'),
    ('U3ba', 'native/src/editor/frame_ai_values.cpp', 'if (includeSplines && !out.hit)', 'Separate desktop command spline pass after a mesh miss'),
    ('U3ba', 'native/src/editor/frame_ai_values.cpp', 'out.worldPos   = prevWp +', 'Desktop command screen fraction used as a world interpolation weight'),
    ('U3ba', WEB, 'const curve=surface&&(!spline', 'Browser-only navigation priority'),
    ('U3ba', WEB, 'FrameWasmCore.chordParameter(', 'Individual perspective conversion call per qualifying chord'),
    ('U3az', 'native/src/scene/animation.cpp', 'liveCount + remaining - 1', 'Desktop-only backward merge of live and journal tracks'),
    ('U3az', WEB, 'frameChannels.has(n.nativeHash)', 'Hierarchy eligibility keyed by a native GUID instead of the UI owner'),
    ('U3az', WEB, 'keys:new Map(t.keys.map', 'Second deep copy of every restored key'),
    ('U3ay', WEB, 'replace(/^(pose|tag|mat):', 'Browser channel reference pattern in copy and import'),
    ('U3ay', WEB, "if(cameraConfig())for(const o of specs)", 'Browser camera override on Merge'),
    ('U3ay', 'native/src/scene/scene_store.cpp', 'if (hasEnabledCam) copy.flags', 'Clipboard camera search and override'),
    ('U3ay', 'native/src/scene/scene_hierarchy.cpp', 'if (hasEnabledCam) copy.flags', 'Duplicate and Instance bake camera searches'),
    ('U3ay', 'native/src/io/hash_codec.cpp', 'if (hasEnabledCamera) desc.flags', 'Desktop import camera override'),
    ('U3ax', WEB, 'pending.push(transformParent(hash),poseConstraints.get(hash)', 'Independent browser navigation dependency traversal'),
    ('U3ax', 'native/src/scene/scene_store.cpp', 'auto chainHasPsrTrack =', 'Desktop direct locator and parent scan'),
    ('U3aw', WEB, 'Make an independent copy using the native object copy transaction', 'Browser-only Duplicate contract'),
    ('U3aw', 'native/src/editor/command_service.cpp', 'scene.update scene.duplicate scene.delete', 'Separate Duplicate eligibility in the pending command list'),
    ('U3av', 'native/src/scene/scene_history.cpp', 'link(guid).has_value() == restore', 'Desktop presence-only replay rule for non-group records'),
    ('U3av', WEB, 'g.before = snapshotFrames();', 'Unconditional whole-scene gesture snapshot after Duplicate'),
    ('U3au', WEB, 'const mergedAuthorData = FrameAuthorData.merge(FrameAuthorData.root()', 'Unconditional second root merge after geometry import'),
    ('U3au', WEB, 'a.authorData = FrameAuthorData.envelope(a.authorData)', 'Clone an admitted envelope again with every metadata read'),
    ('U3au', 'native/src/editor/author_contract.cpp', 'seenRet.insert(pos, rv)', 'Repeated insertion shifts during retired ID admission'),
    ('U3at', WEB, 'ids = new Set(roots.flatMap(h => objectDescendants(h)))', 'Separate clipboard capture traversal'),
    ('U3at', WEB, 'frameSelectionRoots(g.copySources', 'Browser Duplicate root filtering'),
    ('U3at', WEB, 'ids = drop ? null : new Set(roots.flatMap', 'Rebuild copy coverage for each root'),
    ('U3at', 'native/src/scene/scene_hierarchy.cpp', 'SceneStore::duplicateRoots(', 'Separate desktop copy traversal'),
    ('U3at', 'native/src/scene/scene_hierarchy.cpp', 'rootGuidSet.contains(original)', 'Reconstruct copied root set'),
    ('U3at', 'native/src/editor/transform_gizmo.cpp', 'duplicatedCreateSnaps_.push_back', 'Walk copied subtrees and snapshot them a second time'),
    ('U3as', WEB, 'owners > reservationLimits.owners', 'Browser document admission guard'),
    ('U3as', WEB, 'ids.size > reservationLimits.ownerIds', 'Browser owner admission guard'),
    ('U3as', 'native/src/io/hash_codec.cpp', 'AuthorDataStore::withinLedgerLimits(owners, ids)', 'Desktop HASH counter guard'),
    ('U3as', 'native/src/editor/author_contract.cpp', 'owners -= prior != 0', 'Separate desktop replacement charging'),
    ('U3ar', WEB, 'data.segments[next.edge]', 'Web cell continuity over named edges'),
    ('U3ar', WEB, "pairs.get([a, b].sort().join('|'))", 'Web delimiter-based cell projection'),
    ('U3ar', WEB, "pairs.has([v, cell[(k + 1) % cell.length]].sort().join(':'))", 'Web v3 boundary lookup'),
    ('U3ar', 'native/wasm/wasm_web_accel_api.cpp', 'cell.loops[li][ri] = {eIdx, rev != 0u}', 'WASM editing packet cell reader'),
    ('U3ap', 'native/src/editor/frame_ai_tools.cpp', 'self.setInstanceParams(eid, *b.instance, false)',
     'Desktop Instance source restore through a generic parameter capture'),
    ('U3ao', WEB, 'function containsNewSource(', 'Web Cloner adoption walk'),
    ('U3ao', WEB, "next = n.type === 'instance' ? (ref ? [ref] : []) : kids.get(n.id) || [];", 'Web recursive replica graph'),
    ('U3ao', 'native/src/scene/scene_hierarchy.cpp', 'void SceneStore::queueReplicaReferences(', 'Desktop source walk'),
    ('U3ao', 'native/src/scene/scene_hierarchy.cpp', 'bool SceneStore::inputsCreateInstanceCycle(', 'Desktop forward and reverse input validation'),
    ('U3an', WEB, 'function fastPatchJobs(', 'Web incident cell and range tiling'),
    ('U3an', WEB, 'function cadEdgeKnots(', 'Web held CAD knot interpolation'),
    ('U3an', WEB, 'function cadEdgeSamples(', 'Web CAD cage display sampler'),
    ('U3an', WEB, 'function organicEdgeSamples(', 'Web Organic cage display sampler'),
    ('U3an', WEB, 'function fastPatchComputeOrigin(', 'Separate Web control origin decision'),
    ('U3an', 'native/src/geometry/spline_patch.cpp', 'bool evaluateSplinePatchIncidentCells(', 'Desktop whole-mesh incident splice'),
    ('U3an', 'native/src/geometry/spline_edit.cpp', 'void applySplineTransformDelta(', 'Desktop whole-cage tangent loop'),
    ('U3al', 'native/src/scene/animation.cpp', 'f64 segmentFraction(', 'Desktop interval fraction'),
    ('U3al', 'native/src/scene/animation.cpp', 'const auto mode = k0.segmentModeTo(k1);', 'Desktop scalar segment mode branch'),
    ('U3al', 'native/src/scene/animation_eval.cpp', 'solveBezierTime(ctrl[0], ctrl[2], ctrl[4], ctrl[6], frame)', 'Packed track absolute time solve'),
    ('U3al', 'native/src/scene/animation_eval.cpp', 'const f64 daHalf = da * 0.5;', 'Separate control-point overflow limiter'),
    ('U3al', 'native/src/scene/animation.cpp', 'if (chain.size() > 64)', 'Depth-truncated motion path loops'),
    ('U3al', 'native/src/editor/frame_ai_animation.cpp', 'vals[k] * unitMul', 'Desktop key authoring metre round trip'),
    ('U3ak', 'native/src/render/material_system.cpp', 'auto rgbeToFloat =', 'Desktop RGBE mantissa conversion'),
    ('U3ak', 'native/src/render/material_system.cpp', 'const bool newRle =', 'Desktop Radiance scanline reader'),
    ('U3ak', 'native/wasm/wasm_web_accel_api.cpp', 'if (readLine().empty()) break;', 'WASM Radiance header scan'),
    ('U3ak', 'native/wasm/wasm_web_accel_api.cpp', 'Truncated RGBE RLE run', 'WASM RGBE run expander'),
    ('U3ak', 'native/wasm/wasm_web_accel_api.cpp', 'std::min(60000.0f, static_cast<float>(scan[o + 0u]) * f)', 'WASM RGBE mantissa conversion'),
    ('U3ak', WEB, 'W = Math.min(512, hdr.width);', 'JavaScript full-size HDR resampling'),
    ('U3ak', WEB, 'data:new Float32Array(raw.buffer,raw.byteOffset+8,width*height*4).slice()', 'Browser decoded HDR copy'),
    ('U3ak', 'native/wasm/frame_wasm_loader.mjs', 'data: new Float32Array(raw.buffer, raw.byteOffset + 8, width * height * 4).slice()', 'Module decoded HDR copy'),
    ('U3ai', WEB, 'function buildChildPairBLAS(', 'JavaScript BLAS builder'),
    ('U3ai', WEB, 'function buildTLAS(', 'JavaScript TLAS builder'),
    ('U3ai', WEB, 'function f32ToF16(', 'HDR JavaScript half conversion'),
    ('U3ai', WEB, 'half[at] = f32ToF16(r);', 'JavaScript HDR pixel decoder'),
    ('U3ai', WEB, 'const p5=n?allocCopy(maxZ.length===n?', 'Separate TLAS allocations for each bound'),
    ('U3ai', WEB, 'clearanceClosest(ex,mem,err,alloc,takeBytes', 'Repack geometry for closest points'),
    ('U3ai', WEB, 'clearanceSwept(ex,mem,err,alloc,takeBytes', 'Repack geometry for swept clearance'),
    ('U3ai', WEB, 'function buildWasm(positions, packedNormals,', 'Private BLAS worker ABI packing'),
    ('U3ai', WEB, "label: 'bounded HASH readback'", 'Dedicated HASH texture staging'),
    ('U3ai', WEB, "const g=res?.kind==='texture'?res.texture:res;", 'Borrow raw textures outside their tracked wrapper'),
    ('U3ah', 'native/src/editor/frame_ai_collaboration.cpp', 'std::string descriptorJson;', 'Temporary descriptor JSON for field preflight and inspection'),
    ('U3ah', 'native/src/editor/frame_ai_collaboration.cpp', 'serializeMiniJsonValue(out.rawValue, out.valueJson)', 'Intermediate scalar serialization for field reads'),
    ('U3ah', 'native/src/editor/frame_ai_collaboration.cpp', 'return jsonText.size() <= fields::kMaxResponseBytes', 'Desktop byte-only field admission'),
    ('U3ah', WEB, 'if (++count > limits.values || depth > 64)', 'Browser-only field reply limits'),
    ('U3ah', WEB, 'return utf8.encode(JSON.stringify(s)).byteLength', 'Temporary Unicode field encodings'),
    ('U3ah', WEB, 'function ownersFor(requested)', 'Private lookup for field owners'),
    ('U3ah', WEB, 'const index = ownersFor(new Set(reads.map(r => r.owner)))', 'Rebuild the validated field owner set'),
    ('U3ag', WEB, 'u = t * za / ((1 - t) * zb + t * za)', 'Browser perspective chord conversion'),
    ('U3ag', 'native/src/app_frame/viewport_picking.cpp', 'prevD + (curD - prevD) * u', 'Linear screen depth for a 3D spline hit'),
    ('U3ag', 'native/src/geometry/mesh_edit.cpp', 'const f64 local = (u * wa) /', 'Separate polygon cut chord conversion'),
    ('U3ag', WEB, 'const remaining = new Set(created)', 'Browser spline copy chain search'),
    ('U3ag', WEB, 'values=fs.map(f=>frameKeyNumbers(ch.t,ch.t.keys.get(f))[ch.axis])', 'Browser Curves value extrema'),
    ('U3ag', 'native/src/ui/editor_ui_frame.cpp', 'kf.value + kf.inTangent.y * 0.5', 'Desktop half-handle range estimate'),
    ('U3ag', 'native/src/editor/frame_ai_bridge.cpp', 'for (const auto& [leaf, binding] : refs)', 'Repeated batch result traversal by leaf'),
    ('U3ag', 'native/src/io/hash_codec.cpp', 'importedVertexAliases', 'Per-vertex nested import alias lists'),
    ('U3ag', 'native/src/scene/scene_store_helpers.cpp', 'evaluatePolygonMorphPreservingVertices(', 'Separate mesh reconstruction after Morph evaluation'),
    ('U3af', WEB, 'o.integer && !Number.isSafeInteger(value)', 'Independent parameter integer check'),
    ('U3af', WEB, 'function frameCurvesTriangulate2D(', 'Browser dependency triangulation'),
    ('U3af', 'native/src/ui/editor_ui_helpers.cpp', 'buildCurvesDelaunay2D(', 'Desktop dependency triangulation'),
    ('U3af', WEB, 'mesh.creasePolicy===0?0.7193398', 'JS normal uniform cosine'),
    ('U3af', WEB, 'policy===0?0.7193398:angle===90', 'Separate Fast Patch LOD cosine'),
    ('U3af', 'native/wasm/frame_wasm_loader.mjs', 'creaseCos: Math.cos(angle', 'Standalone polygon threshold calculation'),
    ('U3af', WEB, 'const dataOwner=strMax(32),dataRevision=', 'Inline author and field schemas'),
    ('U3af', WEB, "reqObj({ type: str, name: str, parent: str, inputs: array(str, 128), params: anyParams }", 'JS scene creation argument schema'),
    ('U3af', 'native/src/editor/frame_ai_values.cpp', 'bool validateCanonicalParamsKeys(', 'Independent desktop parameter name lists'),
    ('U3af', 'native/src/editor/frame_ai_collaboration.cpp', 'return scene.structureRevision() + scene.transformRevision()', 'Additive collaboration revision'),
    ('U3af', 'native/src/editor/frame_ai_tools.cpp', 'std::abs((*meshes)[mc.meshIndex].creaseAngleDeg - mc.creaseAngleDeg) > 1e-4f', 'Approximate crease history comparison'),
    ('U3af', 'native/src/geometry/canonical_mesh.cpp', 'std::cos((creaseDegD + 1e-5)', 'Shifted desktop crease threshold'),
    ('U3af', WEB, 'named.set(String(index), value)', 'JS batch index and alias table'),
    ('U3af', 'native/src/editor/frame_ai_bridge.cpp', 'symbols->resolve(target,', 'Desktop batch result lookup during dispatch'),
    ('NAV-14', WEB, 'pendingWheel.x=event.clientX', 'Pending tick uses the last cursor location for every input'),
    ('U3ae', WEB, 'const next=depth/factor', 'JS perspective cursor shift'),
    ('U3ae', WEB, 'function emptyGridPoint(', 'JS guide intersection'),
    ('U3ae', 'native/src/scene/viewport_camera.cpp', 'oldHalfH - newHalfH', 'Native independent Ortho translation'),
    ('U3ae', 'native/src/scene/viewport_camera.cpp', 'anchor + toEye * scale', 'Native drift toward a nearby sample'),
    ('U3ae', 'native/src/scene/viewport_camera.cpp', 'std::abs(gHit.x) <= 1000.0', 'Native 1000 metre guide'),
    ('U3ad', WEB, 'return [[e[0], n, o, i], [i, a, s, e[3]]]', 'JS cubic split computation'),
    ('U3ad', 'native/src/geometry/spline_edit.cpp', 'const Vec3d q0 = lerp3(p0, p1, t)', 'Standalone desktop de Casteljau'),
    ('U3ad', 'native/src/geometry/spline_line_cut.cpp', 'bool splitSplineSegmentExact(', 'Private cut subdivision and loop rewrite'),
    ('U3ad', 'native/src/geometry/spline_line_cut.cpp', 'u32 executeWorldCut(', 'Desktop world-plane cut adapter'),
    ('U3ad', 'native/src/app_frame/main.cpp', 'unprojOnPlane(splineLineCutStartPx', 'Desktop reprojection onto the cage center plane'),
    ('U3ad', 'native/src/editor/frame_ai_editing.cpp', 'spline_edit::splineLineCut(', 'Local XY cut from unprojected screen numbers'),
    ('U3ab', WEB, 'function tangentStar(', 'JS tangent gathering per selected vertex'),
    ('U3ab', WEB, 'function equalTangents(', 'JS tangent equalization'),
    ('U3ab', WEB, 'function carryTangent(', 'JS tangent rotation and length ratio'),
    ('U3ab', WEB, 'function coupleTangents(', 'JS coupled tangent updates'),
    ('U3ab', 'native/src/geometry/spline_edit.cpp', 'auto transformSib =', 'Separate desktop sibling rotation'),
    ('U3ab', 'native/src/geometry/spline_edit.cpp', 'std::vector<Vec3d*> nz;', 'Separate desktop Equal handle collection'),
    ('U3ab', 'native/src/geometry/spline_edit.cpp', 'auto scaleCageMmToM =', 'Retopology cage conversion lambda'),
    ('U3aa', WEB, 'function fastPatchLodChain(', 'JS patch subdivision chain'),
    ('U3aa', WEB, 'const measurePatchPx=', 'JS patch projection and tier selection'),
    ('U3aa', 'native/src/geometry/spline_patch.cpp', 'u32 computeAutoLodSubdiv(', 'Desktop diameter thresholds'),
    ('U3aa', 'native/src/geometry/spline_patch.cpp', 'std::vector<u32> splinePatchLodChain(', 'Allocated desktop patch chain'),
    ('U3aa', 'native/src/geometry/fast_patch_topology.cpp', 'inline u32 organicEffectiveSubdiv(', 'Separate organic subdivision cap for compute plans'),
    ('G19-01', WEB, 'const i = s.text.indexOf(query, at)', 'Browser literal document search and truncation loop'),
    ('G19-01', 'native/src/editor/frame_ai_values.cpp', 'size_t utf8ByteOffsetToUtf16(',
     'Native document match prefix recount'),
    ('G12-02', WEB, 'const split = i => i > 0 && i < before.length',
     'Browser document edit surrogate boundary test'),
    ('G12-02', 'native/src/editor/frame_ai_values.cpp', 'bool utf16OffsetToUtf8Byte(',
     'Desktop document edit range walker'),
    ('G19-02', WEB, 'known.filter(n => n.nativeHash', 'Document reference scan through all objects per mention'),
    ('G19-02', 'native/src/editor/frame_ai_views.cpp', 'auto startsWithObjectPrefix',
     'Independent desktop inspection grammar'),
    ('G19-02', WEB, 'const remapped = incoming.replace(', 'Browser import reference substitution expression'),
    ('G19-02', 'native/src/scene/scene_data.hpp', 'auto isObjectPrefix', 'Desktop import reference grammar'),
    ('G19-02', 'native/src/io/hash_codec.cpp', 'hexGuidRemap.reserve(', 'Second scene-wide map for imported text'),
    ('G22-02', 'native/src/scene/scene_hierarchy.cpp', 'static bool prepareAuthorCopies(',
     'Second desktop author copy planner'),
    ('G22-02', 'native/src/io/file_instance.cpp', 'scene.destroyEntity(instanceId)',
     'Placement destruction and reparenting during file localization'),
    ('G22-02', 'native/src/scene/scene_hierarchy.cpp', 'const Mat4d clonedRootWorld =',
     'World transform round trip when unpacking an Instance'),
    ('G22-01', 'native/src/editor/author_contract.cpp', 'bool parseJsonToFrameValue(',
     'JSON fallback parser for stored author references'),
    ('G22-01', 'native/src/editor/frame_ai_values.cpp', 'bool parseAuthorRecord(',
     'Second author record decoder'),
    ('G22-01', WEB, "if (ref.owner === 'scene') ref.owner = f.root",
     'File-specific second pass over scoped references'),
    ('G22-02', 'native/src/editor/frame_ai_tools.cpp', 'if (ip.sourceGuid.isValid() && !ip.externalFile.empty())',
     'Last field wins when editing an Instance'),
    ('G22-02', WEB, 'if (merged.file && merged.object)',
     'Conflicting Instance update check against the old source'),
    ('G21-01', WEB, 'function cloneBranch(', 'Pre-engine copy of Browser nodes with duplicate native identities'),
    ('G21-01', 'native/src/scene/scene_hierarchy.cpp', 'HistoryCustomOp ordOp{}',
     'Per-drop order replay callbacks'),
    ('G15-04', 'native/src/io/hash_codec.cpp', 'bool parseJsonAuthorStr(',
     'Standalone HASH reference JSON parser'),
    ('G15-04', 'native/src/editor/frame_ai_collaboration.cpp', 'auto frameValueToAuthorEnvelope =',
     'API-only envelope decoder'),
    ('G7-03', 'native/src/editor/author_contract.cpp', 'computeAuthorClosureIds(',
     'Independent clipboard root traversal'),
    ('G11-06', WEB, 'Reflect.ownKeys(descriptors).sort((a, b) => String(a).localeCompare(String(b)))',
     'Locale-dependent recursive author field sort'),
    ('G11-06', 'native/src/editor/frame_ai_collaboration.cpp', '[](const AuthorRecord* a, const AuthorRecord* b) { return a->id < b->id; }',
     'Separate ID sort in the native author getters and replace projection'),
]


def source_bytes(sources, index, units):
    """UTF-8 with LF. JS script bodies include inline data and adapters. Count headers separately."""
    sizes = Counter()
    for block in index['blocks']:
        if block.get('language') == 'js':
            sizes['applicationJs'] += block['bodyBytes']
    if WEB in sources:
        html = sources[WEB]
        start = html.index('const {FrameWasmCore,measureClearance}=')
        end = html.index('})();', html.index('return {FrameWasmCore:api,measureClearance};', start)) + len('})();')
        sizes['frameWasmCore'] = len(html[start:end].encode('utf-8'))
    source_lists = {unit['path']: unit['sourceList'] for unit in units}
    for path, source in sources.items():
        if not path.startswith(('native/src/', 'native/wasm/')):
            continue
        if path.endswith(('.hpp', '.h')):
            key = 'headers'
        elif not path.endswith('.cpp'):
            continue
        elif source_lists[path] in COMMON:
            key = 'commonCpp'
        elif path.startswith('native/wasm/'):
            key = 'wasmAdapterCpp'
        else:
            key = 'desktopCpp'
        sizes[key] += len(source.encode('utf-8'))
    return dict(sizes)


def architecture(rows, links, sources, index):
    proof = links['summary']
    if not proof['sameCode'] or not proof['sameWasm']:
        raise ValueError('Operation evidence needs the exact shipping maps')
    common = {unit['path'] for unit in links['units'] if unit['sourceList'] in COMMON}
    shared = {}
    for route, key in DECISIONS.items():
        uses = [r for r in rows if r['route'] == route and r['disposition'] == 'shared']
        if not uses or not proof.get(key):
            raise ValueError('Missing linked decision or host paths for ' + route)
        implementations = set()
        for row in uses:
            files = {o['file'] for o in row['owners']}
            if WEB not in files or not any(p.startswith('native/wasm/') for p in files) or not files & common:
                raise ValueError('Missing shared source or Web consumer for ' + route)
            implementations.update(files & common)
        shared[route] = dict(link=key, callers=sorted({r['operation'] for r in uses}),
                             commonUnits=sorted(implementations))
    for operation, reason in PARTIAL.items():
        if not any(operation in item['callers'] for item in shared.values()):
            raise ValueError('Missing shared component for ' + operation)
        if reason.startswith('host ') and not any(r['operation'] == operation and r['route'] == reason for r in rows):
            raise ValueError('Missing host decision for ' + operation)
    separate = {}
    adapters = {
        'FrameValue maps C++ containers and JS objects to the shared wire operations':
            locate(sources, WEB, 'function createValues(){', 'function visit(value,key){', 'new constructors[kind]') +
            locate(sources, 'core/frame_value.cpp', 'struct ValueReader {', 'auto writeValue ='),
        'WebGPU traverses explicit BVH nodes and DXR builds driver acceleration structures':
            locate(sources, WEB, 'function buildWasmBLAS(', 'globalThis.frameWasm.buildTLAS(', 'function makeBVHWorker(')
            + locate(sources, 'render/dxr_accel.cpp', 'BuildRaytracingAccelerationStructure(',
                     'D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL'),
        'Browser WheelEvent units and Win32 wheel detents enter different event queues':
            locate(sources, WEB, "onNavigation('wheel',event=>{", 'const unit=event.deltaMode===1?16:')
            + locate(sources, 'gpu/win32_window.cpp', 'GET_WHEEL_DELTA_WPARAM(wp)'),
        'The graphics host owns resource fences, LOD installation and draw scheduling':
            locate(sources, WEB, 'async function runFastPatchLodQueue(', 'function bindFastPatchLodToMesh(')
            + locate(sources, 'app_frame/main.cpp', 'scene.updateSplinePatchAutoLodViews(lodViews, componentEdit)')
            + locate(sources, WEB, 'function encodeWireRaster(', 'fn shortRow(', 'fn rasterEdge(',
                     'out.draw(3,Math.ceil(row.edges/16))', 'out.draw(3,Math.ceil(row.edges/2),0,256)',
                     'fn wirePair(', 'if(stable)target.bundle=out.finish()', 'let stride=1u<<shift;',
                     'function topologyGroups(', 'edgeKinds: edgeAdjacency', 'fn emitsEdge(')
            + locate(sources, 'render/visbuf_renderer.cpp', 'const bool isPureWireOrIso ='),
        'WebGPU device acquisition belongs to the browser': locate(sources, WEB, 'navigator.gpu.requestAdapter('),
        'The browser and desktop supply different file grants and paths': locate(sources, WEB, 'function pickerTarget(')
            + locate(sources, 'app_frame/main.cpp', 'case ui::EditorHostEvent::LinkExternalInstanceFile:'),
        'JS must reject accessors before reading user values': locate(sources, WEB, 'function frameCopyJson(input',
                                                                  'JSON accessors and hidden properties'),
        'The desktop owns the window and OS pointer messages': locate(sources, 'gpu/win32_window.cpp', 'PeekMessageW(', 'case WM_POINTERDOWN:'),
    }
    retired = {}
    for issue, path, needle, name in RETIRED:
        if needle in sources[path]:
            raise ValueError('Retired code returned in ' + path)
        retired[name] = issue
    # Close a complete responsibility separately from the operations which
    # still create and install host-specific payloads. Require the actual call
    # routes, both storage instantiations and the deleted dispatchers above.
    journal = shared['portable transaction journal']
    if set(journal['callers']) != {'api.batch', 'edit.history'}:
        raise ValueError('Both batch and history must use the document journal')
    ingress = shared['portable command input validation']['callers']
    ticketed = shared['portable admission and transaction policy']['callers']
    if not set(ticketed) < set(ingress):
        raise ValueError('Coordination must have validation without a transaction ticket')
    ownership = {
        'Public command catalogue and argument validation': dict(
            status='shared', owner=proof['commandValidation']['catalog'],
            state='Immutable names, IDs, argument rules, permissions and admission flags',
            decisions=['portable command input validation', 'portable admission and transaction policy'],
            operations=len(ingress), ticketed=len(ticketed), coordination=sorted(set(ingress) - set(ticketed)),
            publication='Host discovery projections. Validate before opening a ticket. Revalidate resolved arguments.',
            results='Accepted policy or a field error before effects. Host extensions remain separate.',
            invalidation='Rebuild the browser projection and both binaries when a rule changes.'),
        'Scene history chronology': dict(
            status='shared', owner=proof['transactionJournal']['header'],
            state='Transaction IDs, staged operations, unified byte-budget ledger and both ordered branches',
            decisions=['portable transaction journal', 'portable history retention', 'portable history budget ledger'],
            publication='Append after admission. Reverse a rejected prefix without moving the original transaction.',
            results='Depth, head and byte totals from the journal. Host payload labels and resident sizes.',
            invalidation='Release abandoned Redo after publication. Invalidate displaced keys on eviction or reset.'),
        'Scene transaction execution': dict(
            status='partial', operations=['edit.history', 'api.batch'],
            decisions=['portable compact history payloads', 'portable batch path compilation and rollback'],
            remaining=['Host GPU geometry/copy inverse payloads and device-specific archive readback',
                       'Full-scene fallback payload installation for animation, morph, physics and plugin commands',
                       'Host command execution']),
        'Document and command ownership': dict(
            status='partial', remaining=['Identity and row storage', 'Authoritative selection and mutation dispatch',
                                         'Clipboard and merge payloads', 'Normalized input',
                                         'Host command effects, dynamic values and result references']),
        'FrameValue': dict(
            status='partial', decisions=['portable FrameValue wire rules'],
            owner='native/src/core/frame_value_wire.hpp',
            remaining=['Host tree traversal, string interning, command key ordering and storage adapters']),
    }
    return dict(ownership=ownership, singleImplementation=shared, partial=PARTIAL, separate=separate, adapters=adapters,
                removed=retired, sourceBytes=source_bytes(sources, index, links['units']))


ARCHIVE = '38b61e421742d13dc57330692f6a157432fa7efe'


def receipt_for(stage):
    """Read current measurements from the checkout and older ones from the same Git history."""
    if not re.fullmatch(r'U[0-9]+(?:\.[0-9]+)?[a-z]*(?:-catalogue|-cleanup)?', stage):
        raise ValueError(f'Invalid stage {stage!r}')
    path = Path('native/evidence', stage + '.json')
    try:
        data = path.read_bytes()
    except FileNotFoundError:
        blob = f'{ARCHIVE}:{path.as_posix()}'
        try:
            data = subprocess.check_output(['git', 'cat-file', 'blob', blob], stderr=subprocess.PIPE)
        except subprocess.CalledProcessError as error:
            raise FileNotFoundError(f'Missing {blob}. Check the stage name and local Git history.') from error
    return json.loads(data)


def trend(receipt):
    """Show only recorded measurements. Early stages may lack an architecture review."""
    review = receipt.get('architecture', {})
    return dict(stage=receipt['stage'], revision=receipt.get('revision'),
                reviewed={key: len(review[key]) for key in ('singleImplementation', 'partial', 'separate',
                                                           'adapters', 'removed') if key in review},
                ownership={k: v['status'] for k, v in review.get('ownership', {}).items()},
                sourceBytes=review.get('sourceBytes'),
                deliveryBytes={name: item['bytes'] for name, item in receipt.get('artifacts', {}).items()},
                performance=receipt.get('measuredOperations'))


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description='Compare current and archived release measurements.')
    parser.add_argument('stages', nargs='+')
    args = parser.parse_args()
    print(json.dumps([trend(receipt_for(stage)) for stage in args.stages], indent=2))
