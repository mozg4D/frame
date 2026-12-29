#include "core/pure_math.hpp"
#include "scene_store_internal.hpp"
#include <cstring>

namespace frame {

using namespace store_detail;

namespace {

struct FormulaParser {
    std::string_view src;
    size_t           pos = 0;
    const std::unordered_map<std::string, f64>& vars;
    bool             ok  = true;

    void skipWs() {
        while (pos < src.size() && std::isspace(static_cast<unsigned char>(src[pos]))) ++pos;
    }
    bool match(char c) {
        skipWs();
        if (pos < src.size() && src[pos] == c) { ++pos; return true; }
        return false;
    }
    f64 parseExpr(int depth = 0) {
        if (depth > 32) { ok = false; return 0.0; }
        f64 v = parseTerm(depth + 1);
        while (ok) {
            if (match('+'))      v += parseTerm(depth + 1);
            else if (match('-')) v -= parseTerm(depth + 1);
            else break;
        }
        return v;
    }
    f64 parseTerm(int depth) {
        if (depth > 32) { ok = false; return 0.0; }
        f64 v = parsePow(depth + 1);
        while (ok) {
            if (match('*')) v *= parsePow(depth + 1);
            else if (match('/')) {
                const f64 d = parsePow(depth + 1);
                if (std::abs(d) < 1e-15) { ok = false; return 0.0; }
                v /= d;
            } else break;
        }
        return v;
    }
    f64 parsePow(int depth) {
        if (depth > 32) { ok = false; return 0.0; }
        f64 v = parseUnary(depth + 1);
        if (ok && match('^')) {
            const f64 e = parsePow(depth + 1);
            v = std::pow(v, e);
        }
        return v;
    }
    f64 parseUnary(int depth) {
        if (depth > 32) { ok = false; return 0.0; }
        if (match('+')) return parseUnary(depth + 1);
        if (match('-')) return -parseUnary(depth + 1);
        return parsePrimary(depth + 1);
    }
    f64 parsePrimary(int depth) {
        if (depth > 32) { ok = false; return 0.0; }
        skipWs();
        if (pos >= src.size()) { ok = false; return 0.0; }
        if (match('(')) {
            const f64 v = parseExpr(depth + 1);
            if (!match(')')) ok = false;
            return v;
        }
        if (std::isdigit(static_cast<unsigned char>(src[pos])) || src[pos] == '.') {
            const size_t st = pos;
            while (pos < src.size() && (std::isdigit(static_cast<unsigned char>(src[pos])) || src[pos] == '.')) ++pos;
            if (pos < src.size() && (src[pos] == 'e' || src[pos] == 'E')) {
                ++pos;
                if (pos < src.size() && (src[pos] == '+' || src[pos] == '-')) ++pos;
                while (pos < src.size() && std::isdigit(static_cast<unsigned char>(src[pos]))) ++pos;
            }
            const std::string tok(src.substr(st, pos - st));
            char* ep = nullptr;
            const f64 v = std::strtod(tok.c_str(), &ep);
            if (!ep || ep == tok.c_str() || !std::isfinite(v)) { ok = false; return 0.0; }
            return v;
        }
        if (std::isalpha(static_cast<unsigned char>(src[pos])) || src[pos] == '_') {
            const size_t st = pos;
            while (pos < src.size() && (std::isalnum(static_cast<unsigned char>(src[pos])) || src[pos] == '_' || src[pos] == '.')) ++pos;
            const std::string ident(src.substr(st, pos - st));
            if (match('(')) {
                std::vector<f64> args;
                if (!match(')')) {
                    for (;;) {
                        args.push_back(parseExpr(depth + 1));
                        if (!ok) return 0.0;
                        if (match(',')) continue;
                        if (match(')')) break;
                        ok = false;
                        return 0.0;
                    }
                }
                if (ident == "sin"   && args.size() == 1) return std::sin(args[0]);
                if (ident == "cos"   && args.size() == 1) return std::cos(args[0]);
                if (ident == "tan"   && args.size() == 1) return std::tan(args[0]);
                if (ident == "abs"   && args.size() == 1) return std::abs(args[0]);
                if (ident == "sqrt"  && args.size() == 1 && args[0] >= 0.0) return std::sqrt(args[0]);
                if (ident == "floor" && args.size() == 1) return std::floor(args[0]);
                if (ident == "ceil"  && args.size() == 1) return std::ceil(args[0]);
                if (ident == "min"   && args.size() == 2) return std::min(args[0], args[1]);
                if (ident == "max"   && args.size() == 2) return std::max(args[0], args[1]);
                if (ident == "clamp" && args.size() == 3) return std::clamp(args[0], std::min(args[1], args[2]), std::max(args[1], args[2]));
                if (ident == "lerp"  && args.size() == 3) return args[0] + (args[1] - args[0]) * args[2];
                ok = false;
                return 0.0;
            }
            if (auto it = vars.find(ident); it != vars.end()) return it->second;
            ok = false;
            return 0.0;
        }
        ok = false;
        return 0.0;
    }
};

bool evalSceneControlFormula(std::string_view expr, const std::unordered_map<std::string, f64>& vars, f64& outVal) {
    FormulaParser p{expr, 0, vars, true};
    const f64 v = p.parseExpr(0);
    p.skipWs();
    if (!p.ok || p.pos != expr.size() || !std::isfinite(v)) return false;
    outVal = v;
    return true;
}

struct ProgramChangeLog {
    std::unordered_map<Guid128, std::pair<SceneFrame, SceneFrame>, Guid128Hash> transforms;
    std::unordered_map<u32, std::pair<MaterialRecord, MaterialRecord>> materials;
    struct FieldDelta {
        Guid128         owner{};
        std::string     name;
        bool            existedBefore = false;
        FrameFieldEntry before{};
        FrameFieldEntry after{};
    };
    std::vector<FieldDelta>          fields;
    std::vector<HistoryEntityMetaOp> metaOps;
    struct TagDelta {
        Guid128          guid{};
        bool             isMorph = false;
        MorphTag         beforeMorph{}, afterMorph{};
        SplinePhysicsTag beforePhys{}, afterPhys{};
    };
    std::vector<TagDelta> tagOps;

    void noteTransform(Guid128 g, const SceneFrame& before, const SceneFrame& after) {
        auto it = transforms.find(g);
        if (it == transforms.end()) transforms.emplace(g, std::make_pair(before, after));
        else it->second.second = after;
    }
    void noteMaterial(u32 idx, const MaterialRecord& before, const MaterialRecord& after) {
        auto it = materials.find(idx);
        if (it == materials.end()) materials.emplace(idx, std::make_pair(before, after));
        else it->second.second = after;
    }
    void noteField(Guid128 owner, const std::string& name, bool existed,
                   const FrameFieldEntry& before, const FrameFieldEntry& after) {
        for (auto& f : fields) {
            if (f.owner == owner && f.name == name) { f.after = after; return; }
        }
        fields.push_back({owner, name, existed, before, after});
    }
};

} // namespace

static bool applySceneControlPropertyImpl(SceneStore& self,
                                          const std::string& targetNameOrGuid,
                                          const std::string& p,
                                          f64 v,
                                          bool boolVal,
                                          ProgramChangeLog* log) {
    if (!std::isfinite(v)) return false;

    // FrameFields write: property "field.<name>" (target empty = root, or entity GUID/name)
    if (p.starts_with("field.")) {
        Guid128 owner{};
        if (!targetNameOrGuid.empty()) {
            EntityId te = EntityId::invalid();
            if (auto g = Guid128::fromHex(targetNameOrGuid)) te = self.findByGuid(*g);
            else {
                for (u32 i = 0; i < self.count(); ++i) {
                    if (self.names()[i] == targetNameOrGuid) { te = self.entityIds()[i]; break; }
                }
            }
            if (!te.isValid() || !self.isAlive(te)) return false;
            owner = self.guids()[self.toDense(te)];
        }
        const std::string fname = p.substr(6);
        const FrameFieldEntry* prev = self.fields().read(owner, fname);
        const bool existed = (prev != nullptr);
        const FrameFieldEntry before = existed ? *prev : FrameFieldEntry{};
        if (existed && before.kind == "number" && before.numVal == v) return true;
        FrameFieldEntry fe{};
        fe.name   = fname;
        fe.kind   = "number";
        fe.numVal = v;
        if (!self.fields().write(owner, fe)) return false;
        if (log) {
            const FrameFieldEntry* cur = self.fields().read(owner, fname);
            log->noteField(owner, fname, existed, before, cur ? *cur : fe);
        }
        return true;
    }

    // Material write: target "material:<nameOrIdx>" or property "mat.<h|s|l|rough|metal|opac>"
    if (targetNameOrGuid.starts_with("material:") || p.starts_with("mat.")) {
        u32 matIdx = kInvalidU32;
        std::string mKey = targetNameOrGuid.starts_with("material:") ? targetNameOrGuid.substr(9) : targetNameOrGuid;
        if (!mKey.empty()) {
            for (u32 i = 0; i < static_cast<u32>(self.materials().size()); ++i) {
                if (self.materials()[i].name == mKey) { matIdx = i; break; }
            }
            if (matIdx == kInvalidU32 && std::isdigit(static_cast<unsigned char>(mKey[0]))) {
                const u32 idx = static_cast<u32>(std::strtoul(mKey.c_str(), nullptr, 10));
                if (idx < self.materials().size()) matIdx = idx;
            }
        }
        if (matIdx == kInvalidU32 && self.selectedEntity().isValid() && self.isAlive(self.selectedEntity())) {
            matIdx = self.materialIds()[self.toDense(self.selectedEntity())];
        }
        if (matIdx < self.materials().size() && !self.isDefaultMaterial(matIdx)) {
            const MaterialRecord before = self.materials()[matIdx];
            MaterialRecord mr = before;
            const std::string sub = p.starts_with("mat.") ? p.substr(4) : p;
            if (sub == "h")          mr.h     = std::fmod(std::fmod(v, 360.0) + 360.0, 360.0);
            else if (sub == "s")     mr.s     = std::clamp(v, 0.0, 100.0);
            else if (sub == "l")     mr.l     = std::clamp(v, 0.0, 100.0);
            else if (sub == "rough") mr.rough = std::clamp(v, 0.0, 100.0);
            else if (sub == "metal") mr.metal = std::clamp(v, 0.0, 100.0);
            else if (sub == "opac")  mr.opac  = std::clamp(v, 0.0, 100.0);
            else return false;
            self.updateMaterial(matIdx, mr);
            if (log) log->noteMaterial(matIdx, before, mr);
            return true;
        }
        if (targetNameOrGuid.starts_with("material:")) return false;
    }

    EntityId target = self.selectedEntity();
    if (!targetNameOrGuid.empty()) {
        if (auto g = Guid128::fromHex(targetNameOrGuid)) {
            target = self.findByGuid(*g);
        } else {
            for (u32 i = 0; i < self.count(); ++i) {
                if (self.names()[i] == targetNameOrGuid) { target = self.entityIds()[i]; break; }
            }
        }
    }
    if (!target.isValid() || !self.isAlive(target)) return false;
    const u32 sl = self.toDense(target);
    const Guid128 tGuid = self.guids()[sl];

    if (p == "visible") {
        const bool before = (self.flags()[sl] & kEntityVisible) != 0;
        self.setVisible(target, boolVal);
        if (log && before != boolVal) {
            log->metaOps.push_back(HistoryEntityMetaOp::make<bool>(tGuid, EntityMetaField::Visible, before, boolVal));
        }
        return true;
    }
    if (p == "enabled") {
        const bool before = (self.flags()[sl] & kEntityEnabled) != 0;
        if (log && boolVal && !before && self.kinds()[sl] == EntityKind::Camera) {
            for (u32 ci = 0; ci < self.count(); ++ci) {
                if (ci != sl && self.kinds()[ci] == EntityKind::Camera &&
                    (self.flags()[ci] & kEntityEnabled) != 0) {
                    log->metaOps.push_back(HistoryEntityMetaOp::make<bool>(
                        self.guids()[ci], EntityMetaField::Enabled, true, false));
                }
            }
        }
        self.setEnabled(target, boolVal);
        if (log && before != boolVal) {
            log->metaOps.push_back(HistoryEntityMetaOp::make<bool>(tGuid, EntityMetaField::Enabled, before, boolVal));
        }
        return true;
    }
    if (p == "physics.enabled") {
        if (auto* pt = self.physicsTag(target)) {
            if (pt->enabled == boolVal) return true;
            const SplinePhysicsTag before = *pt;
            pt->enabled = boolVal;
            if (log) log->tagOps.push_back({tGuid, false, {}, {}, before, *pt});
            return true;
        }
        return false;
    }
    if (p == "physics.gravityY") {
        if (auto* pt = self.physicsTag(target)) {
            const f64 nextGy = std::clamp(v, -100.0, 100.0);
            if (pt->gravity.y == nextGy) return true;
            const SplinePhysicsTag before = *pt;
            pt->gravity.y = nextGy;
            if (log) log->tagOps.push_back({tGuid, false, {}, {}, before, *pt});
            return true;
        }
        return false;
    }
    if (p == "pos.x" || p == "pos.y" || p == "pos.z") {
        const auto before = self.localFrames()[sl];
        const unsigned axis = p == "pos.x" ? 0u : p == "pos.y" ? 1u : 2u;
        const auto after = before.withComponents(Mat4d::translation({v, v, v}), 1u << axis, false);
        if (!after.finite()) return false;
        self.setLocalTransform(target, after);
        if (log) log->noteTransform(tGuid, before, after);
        return true;
    }
    if (p == "rot.x" || p == "rot.y" || p == "rot.z") {
        const auto before = self.localFrames()[sl];
        const auto mm = before.millimetres();
        Mat4d lin = mm;
        lin.m[12] = 0.0; lin.m[13] = 0.0; lin.m[14] = 0.0;
        Mat4d R = Mat4d::polarDecomposeBasis(lin);
        R.m[12] = 0.0; R.m[13] = 0.0; R.m[14] = 0.0;
        if (R.determinant3x3() < 0.0) {
            R.m[0] = -R.m[0]; R.m[1] = -R.m[1]; R.m[2] = -R.m[2];
        }
        const Mat4d invR = Mat4d::inverseAffine(R);
        const Mat4d S = Mat4d::mulAffine(invR, lin);
        auto matFinite = [](const Mat4d& mat) {
            for (f64 x : mat.m) if (!std::isfinite(x)) return false;
            return true;
        };
        if (!matFinite(R) || !matFinite(S)) return false;
        Vec3d r = Mat4d::extractEulerXYZ(R);
        if (p == "rot.x") r.x = v * (kPiD / 180.0);
        else if (p == "rot.y") r.y = v * (kPiD / 180.0);
        else r.z = v * (kPiD / 180.0);
        Mat4d nextLin = Mat4d::mulAffine(Mat4d::trs({}, r, {1.0, 1.0, 1.0}), S);
        nextLin.m[12] = mm.m[12]; nextLin.m[13] = mm.m[13]; nextLin.m[14] = mm.m[14];
        const auto after = before.withComponents(nextLin, 0, true);
        if (!after.finite()) return false;
        self.setLocalTransform(target, after);
        if (log) log->noteTransform(tGuid, before, after);
        return true;
    }
    if (p == "scl.x" || p == "scl.y" || p == "scl.z") {
        const auto before = self.localFrames()[sl];
        Mat4d mm = before.millimetres();
        const int col = (p == "scl.x") ? 0 : (p == "scl.y" ? 4 : 8);
        const f64 targetLen = std::max(v, 1e-4);
        const Vec3d c{mm.m[col], mm.m[col + 1], mm.m[col + 2]};
        const f64 curLen = length(c);
        if (curLen > 1e-12 && std::isfinite(curLen)) {
            const f64 ratio = targetLen / curLen;
            mm.m[col] *= ratio; mm.m[col + 1] *= ratio; mm.m[col + 2] *= ratio;
        } else {
            mm.m[col] = (p == "scl.x") ? targetLen : 0.0;
            mm.m[col + 1] = (p == "scl.y") ? targetLen : 0.0;
            mm.m[col + 2] = (p == "scl.z") ? targetLen : 0.0;
        }
        const auto after = before.withComponents(mm, 0, true);
        if (!after.finite()) return false;
        self.setLocalTransform(target, after);
        if (log) log->noteTransform(tGuid, before, after);
        return true;
    }
    if (p.starts_with("morph.")) {
        if (auto* mt = self.morphTag(target)) {
            const char* suffix = p.c_str() + 6;
            if (*suffix == '\0') return false;
            u32 pi = kInvalidU32;
            if (std::isdigit(static_cast<unsigned char>(*suffix))) {
                char* ep = nullptr;
                const unsigned long parsed = std::strtoul(suffix, &ep, 10);
                if (ep && *ep == '\0' && parsed < mt->poses.size()) pi = static_cast<u32>(parsed);
            }
            if (pi == kInvalidU32) {
                for (u32 i = 0; i < static_cast<u32>(mt->poses.size()); ++i) {
                    if (mt->poses[i].name == suffix) { pi = i; break; }
                }
            }
            if (pi == kInvalidU32) return false;
            const MorphTag before = *mt;
            const f64 prevW = mt->poses[pi].weight;
            if (mt->setPoseWeight(pi, v)) {
                if (mt->poses[pi].weight == prevW) return true;
                self.markCadDirty();
                if (log) log->tagOps.push_back({tGuid, true, before, *mt, {}, {}});
                return true;
            }
        }
        return false;
    }
    if (p == "extrude.depth" || p == "extrude.bevel") {
        if (const auto* ep = self.extrudeParams(target)) {
            const cad::ExtrudeParams before = *ep;
            cad::ExtrudeParams n = before;
            if (p == "extrude.depth") n.depth = v;
            else {
                const f64 bv = std::max(0.0, v);
                n.bevelSize = bv;
                n.startBevelSize = bv;
                n.endBevelSize = bv;
            }
            if (n.depth == before.depth && n.bevelSize == before.bevelSize &&
                n.startBevelSize == before.startBevelSize && n.endBevelSize == before.endBevelSize) return true;
            self.setExtrudeParams(target, n, false);
            if (log) {
                log->metaOps.push_back(HistoryEntityMetaOp::make<cad::ExtrudeParams>(tGuid, EntityMetaField::ExtrudeParams, before, n));
            }
            return true;
        }
    } else if (p == "plant.growth" || p == "plant.day" || p == "plant.density") {
        if (const auto* pp = self.plantParams(target)) {
            const plants::PlantParams before = *pp;
            plants::PlantParams n = before;
            if (p == "plant.growth") n.growth = std::clamp(v, 0.0, 100.0);
            else if (p == "plant.day") n.dayOfYear = std::clamp(v, 1.0, 365.0);
            else n.density = std::clamp(v, 0.0, 100.0);
            if (n.growth == before.growth && n.dayOfYear == before.dayOfYear && n.density == before.density) return true;
            self.setPlantParams(target, n, false);
            if (log) {
                log->metaOps.push_back(HistoryEntityMetaOp::make<plants::PlantParams>(tGuid, EntityMetaField::PlantParams, before, n));
            }
            return true;
        }
    } else if (p == "camera.fov") {
        if (const auto* cp = self.cameraParams(target)) {
            const CameraParams before = *cp;
            if (!validFovDeg(v)) return false;
            CameraParams n = before; n.fovDeg = v;
            if (n.fovDeg == before.fovDeg) return true;
            self.setCameraParams(target, n, false);
            if (log) {
                log->metaOps.push_back(HistoryEntityMetaOp::make<CameraParams>(tGuid, EntityMetaField::CameraParams, before, n));
            }
            return true;
        }
    } else if (p == "light.intensity" || p == "light.radius") {
        if (const auto* lp = self.lightParams(target)) {
            const LightParams before = *lp;
            LightParams n = before;
            if (p == "light.intensity") n.intensity = static_cast<f32>(std::clamp(v, 0.0, 1e12));
            else n.radius = static_cast<f32>(std::clamp(v, 0.01, 1e9));
            if (n.intensity == before.intensity && n.radius == before.radius) return true;
            self.setLightParams(target, n, false);
            if (log) {
                log->metaOps.push_back(HistoryEntityMetaOp::make<LightParams>(tGuid, EntityMetaField::LightParams, before, n));
            }
            return true;
        }
    } else if (p == "lathe.angle") {
        if (const auto* lp = self.latheParams(target)) {
            const cad::LatheParams before = *lp;
            cad::LatheParams n = before; n.angleDeg = std::clamp(v, 0.0, 360.0);
            if (n.angleDeg == before.angleDeg) return true;
            self.setLatheParams(target, n, false);
            if (log) {
                log->metaOps.push_back(HistoryEntityMetaOp::make<cad::LatheParams>(tGuid, EntityMetaField::LatheParams, before, n));
            }
            return true;
        }
    } else if (p == "cloner.radius" || p == "cloner.countX" || p == "cloner.countZ") {
        if (const auto* cp = self.clonerParams(target)) {
            const ClonerParams before = *cp;
            ClonerParams n = before;
            if (p == "cloner.radius") n.radius = std::max(0.0, v);
            else if (p == "cloner.countX") n.countX = clonerCount(v);
            else n.countZ = clonerCount(v);
            if (n.radius == before.radius && n.countX == before.countX && n.countZ == before.countZ) return true;
            self.setClonerParams(target, n, false);
            if (log) {
                log->metaOps.push_back(HistoryEntityMetaOp::make<ClonerParams>(tGuid, EntityMetaField::ClonerParams, before, n));
            }
            return true;
        }
    }
    return false;
}

bool SceneStore::applySceneControlProperty(const std::string& targetNameOrGuid, const std::string& p, f64 v, bool boolVal) {
    return applySceneControlPropertyImpl(*this, targetNameOrGuid, p, v, boolVal, nullptr);
}

bool SceneStore::applySceneControlWidget(const SceneControlWidget& w) {
    const f64 v = (w.kind == "toggle") ? (w.boolVal ? 1.0 : 0.0) : w.value;
    return applySceneControlProperty(w.targetEntity, w.propertyPath, v, w.boolVal);
}

static u32 evaluateSceneControlProgramImpl(SceneStore& self, const SceneControlProgram& prog, ProgramChangeLog* log) {
    if (!prog.enabled) return 0u;
    std::unordered_map<std::string, f64> vars;
    vars["pi"]    = kPiD;
    vars["frame"] = self.animation().timeline().currentFrame;
    for (const auto& f : self.fields().list(Guid128{})) {
        if (f.kind == "number") vars[f.name] = f.numVal;
        else if (f.kind == "bool") vars[f.name] = f.boolVal ? 1.0 : 0.0;
    }
    u32 applied = 0;
    for (const auto& w : prog.widgets) {
        const f64 wv = (w.kind == "toggle") ? (w.boolVal ? 1.0 : 0.0) : w.value;
        if (!w.id.empty()) vars[w.id] = wv;
        if (w.kind != "button" && !w.propertyPath.empty()) {
            f64 evalV = wv;
            if (!w.formula.empty()) {
                f64 tmp = 0.0;
                if (evalSceneControlFormula(w.formula, vars, tmp)) evalV = tmp;
            }
            if (applySceneControlPropertyImpl(self, w.targetEntity, w.propertyPath, evalV, evalV > 0.5, log)) ++applied;
        }
    }
    for (const auto& fm : prog.formulas) {
        f64 res = 0.0;
        if (evalSceneControlFormula(fm.expression, vars, res)) {
            if (applySceneControlPropertyImpl(self, fm.targetEntity, fm.propertyPath, res, res > 0.5, log)) ++applied;
        }
    }
    return applied;
}

u32 SceneStore::evaluateSceneControlProgram(const SceneControlProgram& prog) {
    return evaluateSceneControlProgramImpl(*this, prog, nullptr);
}

u32 SceneStore::evaluateSceneControlProgramWithUndo(const SceneControlProgram& prog,
                                                    const std::string& label,
                                                    const SceneControlProgram* beforeProgSnapshot) {
    if (!prog.enabled) return 0u;
    ProgramChangeLog log{};
    const u32 applied = evaluateSceneControlProgramImpl(*this, prog, &log);

    HistoryEntry hist{};
    hist.label = label;

    if (!log.transforms.empty()) {
        TransformDeltaEntry tde{};
        for (const auto& [g, pair] : log.transforms) {
            if (pair.first == pair.second) continue;
            const EntityId eid = findByGuid(g);
            TransformDeltaEntry::Item item{};
            item.id           = eid;
            item.guid         = g;
            item.beforeLocal  = pair.first;
            item.afterLocal   = pair.second;
            item.affectsPivot = false;
            tde.items.push_back(item);
        }
        if (!tde.items.empty()) hist.ops.push_back(std::move(tde));
    }

    for (const auto& [matIdx, pair] : log.materials) {
        if (pair.first.toParamsArray() != pair.second.toParamsArray()) {
            hist.ops.push_back(HistoryMaterialOp{matIdx, false, pair.first, pair.second});
        }
    }

    if (!log.metaOps.empty()) {
        std::vector<HistoryEntityMetaOp> coalesced;
        std::unordered_map<std::string, size_t> keyToIdx;
        coalesced.reserve(log.metaOps.size());
        for (auto& mop : log.metaOps) {
            std::string key = mop.entityGuid.toHex();
            key.push_back(':');
            key += std::to_string(static_cast<u32>(mop.field));
            auto it = keyToIdx.find(key);
            if (it == keyToIdx.end()) {
                keyToIdx.emplace(std::move(key), coalesced.size());
                coalesced.push_back(std::move(mop));
            } else {
                auto& dst = coalesced[it->second];
                if (dst.payload.index() == mop.payload.index()) {
                    std::visit([](auto& d, auto&& s) {
                        using D = std::decay_t<decltype(d)>;
                        using S = std::decay_t<decltype(s)>;
                        if constexpr (std::is_same_v<D, S> && !std::is_same_v<D, std::monostate>) {
                            d.after = std::move(s.after);
                        }
                    }, dst.payload, std::move(mop.payload));
                } else {
                    dst.payload = std::move(mop.payload);
                }
            }
        }
        for (auto& mop : coalesced) {
            const bool isNoOp = std::visit([](const auto& p) -> bool {
                using P = std::decay_t<decltype(p)>;
                if constexpr (std::is_same_v<P, std::monostate>) {
                    return true;
                } else {
                    using T = std::decay_t<decltype(p.before)>;
                    if constexpr (requires (const T& a, const T& b) { { a == b } -> std::convertible_to<bool>; }) {
                        return static_cast<bool>(p.before == p.after);
                    } else if constexpr (std::is_trivially_copyable_v<T>) {
                        return std::memcmp(&p.before, &p.after, sizeof(T)) == 0;
                    } else {
                        return false;
                    }
                }
            }, mop.payload);
            if (!isNoOp) hist.ops.push_back(std::move(mop));
        }
    }

    if (!log.fields.empty()) {
        HistoryCustomOp fop{};
        auto undoDeltas = std::move(log.fields);
        auto redoDeltas = undoDeltas;
        const auto payloadBytes = [](const auto& deltas) {
            u64 bytes = vectorHeapBytes(deltas);
            for (const auto& delta : deltas) {
                bytes += stringHeapBytes(delta.name) + fieldHeapBytes(delta.before) + fieldHeapBytes(delta.after);
            }
            return bytes;
        };
        fop.approxBytes = payloadBytes(undoDeltas) + payloadBytes(redoDeltas);
        auto undoFn = [deltas = std::move(undoDeltas)](SceneStore& self) {
            for (auto it = deltas.rbegin(); it != deltas.rend(); ++it) {
                if (it->existedBefore) self.fields_.write(it->owner, it->before);
                else                   self.fields_.remove(it->owner, it->name);
            }
        };
        auto redoFn = [deltas = std::move(redoDeltas)](SceneStore& self) {
            for (const auto& d : deltas) {
                self.fields_.write(d.owner, d.after);
            }
        };
        fop.approxBytes += sizeof(undoFn) + sizeof(redoFn) + 64u; // Callable bodies and conservative type-erasure control storage.
        fop.sceneUndoFn = std::move(undoFn);
        fop.sceneRedoFn = std::move(redoFn);
        hist.ops.push_back(std::move(fop));
    }

    if (!log.tagOps.empty()) {
        HistoryCustomOp top{};
        auto undoDeltas = std::move(log.tagOps);
        auto redoDeltas = undoDeltas;
        const auto payloadBytes = [](const auto& deltas) {
            u64 bytes = vectorHeapBytes(deltas);
            for (const auto& delta : deltas) {
                bytes += morphHeapBytes(delta.beforeMorph) + morphHeapBytes(delta.afterMorph) +
                         physicsHeapBytes(delta.beforePhys) + physicsHeapBytes(delta.afterPhys);
            }
            return bytes;
        };
        top.approxBytes = payloadBytes(undoDeltas) + payloadBytes(redoDeltas);
        auto undoFn = [tdeltas = std::move(undoDeltas)](SceneStore& self) {
            for (auto it = tdeltas.rbegin(); it != tdeltas.rend(); ++it) {
                const EntityId eid = self.findByGuid(it->guid);
                if (!eid.isValid()) continue;
                if (it->isMorph) {
                    if (auto* mt = self.morphTag(eid)) { *mt = it->beforeMorph; self.markCadDirty(); }
                } else {
                    if (auto* pt = self.physicsTag(eid)) { *pt = it->beforePhys; }
                }
            }
        };
        auto redoFn = [tdeltas = std::move(redoDeltas)](SceneStore& self) {
            for (const auto& d : tdeltas) {
                const EntityId eid = self.findByGuid(d.guid);
                if (!eid.isValid()) continue;
                if (d.isMorph) {
                    if (auto* mt = self.morphTag(eid)) { *mt = d.afterMorph; self.markCadDirty(); }
                } else {
                    if (auto* pt = self.physicsTag(eid)) { *pt = d.afterPhys; }
                }
            }
        };
        top.approxBytes += sizeof(undoFn) + sizeof(redoFn) + 64u;
        top.sceneUndoFn = std::move(undoFn);
        top.sceneRedoFn = std::move(redoFn);
        hist.ops.push_back(std::move(top));
    }

    if (beforeProgSnapshot && !prog.id.empty()) {
        bool widgetChanged = (beforeProgSnapshot->widgets.size() != prog.widgets.size());
        for (size_t i = 0; !widgetChanged && i < prog.widgets.size(); ++i) {
            if (beforeProgSnapshot->widgets[i].value != prog.widgets[i].value ||
                beforeProgSnapshot->widgets[i].boolVal != prog.widgets[i].boolVal) {
                widgetChanged = true;
            }
        }
        if (widgetChanged) {
            HistoryCustomOp pop{};
            SceneControlProgram beforeP = *beforeProgSnapshot;
            SceneControlProgram afterP  = prog;
            pop.approxBytes = sceneProgramHeapBytes(beforeP) + sceneProgramHeapBytes(afterP);
            auto undoFn = [beforeP = std::move(beforeP)](SceneStore& self) { self.programs_.set(beforeP); };
            auto redoFn = [afterP = std::move(afterP)](SceneStore& self) { self.programs_.set(afterP); };
            pop.approxBytes += sizeof(undoFn) + sizeof(redoFn) + 64u;
            pop.sceneUndoFn = std::move(undoFn);
            pop.sceneRedoFn = std::move(redoFn);
            hist.ops.push_back(std::move(pop));
        }
    }

    if (!hist.ops.empty()) commitHistory(std::move(hist));
    return applied;
}

} // namespace frame
