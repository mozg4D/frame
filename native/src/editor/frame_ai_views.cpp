#include "editor/command_service.hpp"
#include "frame_ai_internal.hpp"
#include "core/text_encoding.hpp"
#include "core/expansion_budget.hpp"
#include "editor/inspection.hpp"
#include "editor/pixel_plan.hpp"
#include "editor/render_diagnostics.hpp"
#include "editor/replica_graph.hpp"
#include "editor/selection.hpp"
#include "editor/view_state.hpp"
#include "geometry/belt_routing.hpp"
#include "editor/clearance_measurement.hpp"
#include "geometry/patch_mask.hpp"
#include "editor/stock_layout.hpp"
#include <deque>
#include "geometry/mesh_incidence.hpp"

#include <bit>
#include <numbers>

namespace frame::editor {

static CommandResult applyViewCamera(SceneStore& scene, const std::vector<f64>& values,
                                     ViewportCamera& camera, bool mainView) {
    const auto count = values.size();
    auto next = camera;
    next.setViewKind(ViewKind::Perspective);
    if (!next.fromHashCameraArray(values, 0.001, false))
        return {false, "Camera outside projection range", {}, "INVALID_ARGUMENT"};
    camera = next;
    if (mainView) {
        scene.setSavedActiveViewIndex(count >= 23 ? static_cast<u8>(values[21]) : 0u);
        if (count >= 23) scene.setSavedSingleView(values[22] != 0.0);
        for (u8 i = 0; i < 4; ++i)
            scene.setSavedViewShading(i, count == 27 ? view::shadingHashToSaved(static_cast<u8>(values[23 + i]))
                                                      : view::kDefaultSavedShading[i]);
        scene.setSavedHashCamera(values);
    }
    return {true, {}};
}

} // namespace frame::editor

namespace frame::editor::ai_detail {

namespace {

bool exactNonNegU32(const FrameValue& v, u32& out) noexcept {
    if (!v.isNumber()) return false;
    const f64 n = v.asNumber(std::numeric_limits<f64>::quiet_NaN());
    if (!std::isfinite(n) || std::trunc(n) != n || n < 0.0 || n > static_cast<f64>(UINT32_MAX)) return false;
    out = static_cast<u32>(n);
    return true;
}

bool exactNonNegI64(const FrameValue& v, i64& out) noexcept {
    if (!v.isNumber()) return false;
    const f64 n = v.asNumber(std::numeric_limits<f64>::quiet_NaN());
    if (!std::isfinite(n) || std::trunc(n) != n || n < 0.0 || n > 9007199254740991.0) return false;
    out = static_cast<i64>(n);
    return true;
}

bool readFiniteVec3(const FrameValue* v, Vec3d& out) noexcept {
    if (!v || !v->isArray() || v->arrayVal.size() != 3u) return false;
    f64 tmp[3]{};
    for (size_t i = 0u; i < 3u; ++i) {
        if (!v->arrayVal[i].isNumber()) return false;
        tmp[i] = v->arrayVal[i].asNumber(std::numeric_limits<f64>::quiet_NaN());
        if (!std::isfinite(tmp[i])) return false;
    }
    out = {tmp[0], tmp[1], tmp[2]};
    return true;
}

bool readTypedU32(const FrameValue* v, std::span<const u32>& outSpan, std::vector<u32>& scratch) {
    if (!v || v->kind != FrameValue::Kind::TypedBytes || v->typedVal.arrayKind != 4u) return false;
    const auto& bytes = v->typedVal.bytes;
    if ((bytes.size() % sizeof(u32)) != 0u) return false;
    const size_t count = bytes.size() / sizeof(u32);
    if (count == 0u) {
        outSpan = {};
        return true;
    }
    if ((reinterpret_cast<uintptr_t>(bytes.data()) % alignof(u32)) == 0u) {
        outSpan = {reinterpret_cast<const u32*>(bytes.data()), count};
        return true;
    }
    scratch.resize(count);
    std::memcpy(scratch.data(), bytes.data(), bytes.size());
    outSpan = scratch;
    return true;
}

bool readTypedF32(const FrameValue* v, std::span<const f32>& outSpan, std::vector<f32>& scratch) {
    if (!v || v->kind != FrameValue::Kind::TypedBytes || v->typedVal.arrayKind != 6u) return false;
    const auto& bytes = v->typedVal.bytes;
    if ((bytes.size() % sizeof(f32)) != 0u) return false;
    const size_t count = bytes.size() / sizeof(f32);
    if (count == 0u) {
        outSpan = {};
        return true;
    }
    if ((reinterpret_cast<uintptr_t>(bytes.data()) % alignof(f32)) == 0u) {
        outSpan = {reinterpret_cast<const f32*>(bytes.data()), count};
        return true;
    }
    scratch.resize(count);
    std::memcpy(scratch.data(), bytes.data(), bytes.size());
    outSpan = scratch;
    return true;
}

bool unpackPixelColors(const FrameValue& data, size_t expectedCount, std::vector<std::array<f64, 4>>& outRgba) {
    outRgba.clear();
    outRgba.resize(expectedCount);
    if (const auto* rgbaVal = data.findKey("rgba"); rgbaVal && rgbaVal->kind == FrameValue::Kind::TypedBytes) {
        const auto& bytes = rgbaVal->typedVal.bytes;
        const u8 kind = rgbaVal->typedVal.arrayKind;
        if (kind == 0u || kind == 8u) {
            if (bytes.size() != expectedCount * 4u) return false;
            for (size_t i = 0u; i < expectedCount; ++i) {
                for (size_t c = 0u; c < 4u; ++c) outRgba[i][c] = static_cast<f64>(bytes[i * 4u + c]);
            }
            return true;
        }
        if (kind == 6u) {
            if (bytes.size() != expectedCount * 4u * sizeof(f32)) return false;
            for (size_t i = 0u; i < expectedCount; ++i) {
                f32 tmp[4]{};
                std::memcpy(tmp, bytes.data() + i * sizeof(tmp), sizeof(tmp));
                for (size_t c = 0u; c < 4u; ++c) outRgba[i][c] = static_cast<f64>(tmp[c]);
            }
            return true;
        }
        if (kind == 7u) {
            if (bytes.size() != expectedCount * 4u * sizeof(f64)) return false;
            for (size_t i = 0u; i < expectedCount; ++i) {
                std::memcpy(outRgba[i].data(), bytes.data() + i * sizeof(f64) * 4u, sizeof(f64) * 4u);
            }
            return true;
        }
        return false;
    }
    const auto* colorsVal = data.findKey("colors");
    if (!colorsVal || !colorsVal->isArray() || colorsVal->arrayVal.size() != expectedCount) return false;
    for (size_t i = 0u; i < expectedCount; ++i) {
        const auto& row = colorsVal->arrayVal[i];
        if (!row.isArray() || row.arrayVal.size() != 4u) return false;
        for (size_t c = 0u; c < 4u; ++c) {
            if (!row.arrayVal[c].isNumber()) return false;
            outRgba[i][c] = row.arrayVal[c].asNumber(std::numeric_limits<f64>::quiet_NaN());
        }
    }
    return true;
}

bool unpackU32CoordList(const FrameValue* val, size_t expectedCount, std::vector<u32>& out) {
    if (!val) return false;
    if (val->kind == FrameValue::Kind::TypedBytes && val->typedVal.arrayKind == 4u) {
        if (val->typedVal.bytes.size() != expectedCount * sizeof(u32)) return false;
        out.resize(expectedCount);
        if (expectedCount > 0u) std::memcpy(out.data(), val->typedVal.bytes.data(), val->typedVal.bytes.size());
        return true;
    }
    if (!val->isArray() || val->arrayVal.size() != expectedCount) return false;
    out.resize(expectedCount);
    for (size_t i = 0u; i < expectedCount; ++i) {
        if (!exactNonNegU32(val->arrayVal[i], out[i])) return false;
    }
    return true;
}

bool isValidPluginId(std::string_view s) noexcept {
    if (s.empty()) return false;
    const unsigned char c0 = static_cast<unsigned char>(s[0]);
    if (!((c0 >= 'a' && c0 <= 'z') || (c0 >= '0' && c0 <= '9'))) return false;
    for (size_t i = 1u; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    }
    return true;
}

bool isValidPluginOpId(std::string_view s) noexcept {
    if (s.empty()) return false;
    const unsigned char c0 = static_cast<unsigned char>(s[0]);
    if (!(c0 >= 'a' && c0 <= 'z')) return false;
    for (size_t i = 1u; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    }
    return true;
}

CommandResult formatAppearanceReply(const material::AppearanceReport& rep,
                                    const std::vector<u32>& reqCorners,
                                    const std::vector<u32>& reqFaces,
                                    EntityId id) {
    reply::Value uvVal;
    if (rep.hasUv) {
        auto uvSamples = reply::array(reqCorners.size());
        for (size_t i = 0u; i < reqCorners.size(); ++i) {
            reply::item(uvSamples, reply::record({
                {"corner", reqCorners[i]},
                {"value", reply::numbers(rep.uvSamples[i][0], rep.uvSamples[i][1])}
            }));
        }
        uvVal = reply::record({
            {"corners", rep.uvCorners},
            {"sha256", rep.uvSha256},
            {"samples", std::move(uvSamples)}
        });
    }
    auto matsArr = reply::array(rep.materials.size());
    for (const auto& mr : rep.materials) {
        auto fSamples = reply::array(reqFaces.size());
        for (size_t i = 0u; i < reqFaces.size(); ++i) {
            reply::item(fSamples, reply::record({
                {"face", reqFaces[i]},
                {"selected", mr.faceSamples[i] != 0u}
            }));
        }
        reply::item(matsArr, reply::record({
            {"tag", mr.tagUid},
            {"material", mr.materialUid},
            {"triangles", mr.triangles},
            {"samples", std::move(fSamples)}
        }));
    }
    return CommandResult::fields({{"uv", std::move(uvVal)}, {"materials", std::move(matsArr)}}, id);
}

} // namespace

void registerCoreDocumentation(CommandBus& bus, SceneStore& scene,
                               const std::shared_ptr<FrameAiSessionState>& state) {
    // =========================================================================
    // 11. Docs (7 canonical tools — exact Web schemas, UTF-16 range & CAS version!)
    // =========================================================================
    auto docVersionStr = [&scene]() -> std::string {
        return scene.documentation().versionToken();
    };
    auto readDoc = [&scene, docVersionStr](bool withBytes = false) -> CommandResult {
        const auto& doc = scene.documentation();
        auto data = reply::object(withBytes ? 4 : 3);
        reply::field(data, "version", docVersionStr());
        reply::field(data, "revision", doc.revision());
        reply::field(data, "text", doc.text());
        if (withBytes) reply::field(data, "bytes", doc.text().size());
        return CommandResult::data(std::move(data));
    };
    auto writeDoc = [&scene, state, readDoc](std::string text, bool created = false) -> CommandResult {
        if (!SceneDocStore::fits(text))
            return {false, "Documentation offset exceeds uint32", {}, "INVALID_ARGUMENT"};
        if (SceneDocStore::isWhitespaceOnly(text)) text.clear();
        auto& doc = scene.documentation();
        if (text != doc.text()) {
            doc.sealUndoBarrier();
            doc.setText(std::move(text), true);
            if (state && state->effects) {
                state->effects->emitPostEffect(HostNotice::DocsPopupNotify, reply::record({
                    {"version", doc.versionToken()},
                    {"revision", doc.revision()},
                    {"text", doc.text()},
                    {"deleted", doc.text().empty()}
                }));
            }
        }
        return readDoc(created);
    };
    auto staleDoc = [docVersionStr](const CommandArgs& args) {
        return *CommandBus::getArg<std::string>(args, "version") != docVersionStr();
    };
    const CommandResult docConflict{false, "Documentation changed; read current version before editing", {}, "CONFLICT"};

    bus.registerCommand(Operation::DocsCreate,
        [&scene, staleDoc, docConflict, writeDoc](const CommandArgs& args) -> CommandResult {
            if (staleDoc(args)) return docConflict;
            if (!scene.documentation().text().empty()) return {false, "Documentation already exists"};
            return writeDoc(*CommandBus::getArg<std::string>(args, "text"), true);
        });

    bus.registerCommand(Operation::DocsDelete,
        [staleDoc, docConflict, writeDoc](const CommandArgs& args) -> CommandResult {
            if (staleDoc(args)) return docConflict;
            return writeDoc({});
        });

    bus.registerCommand(Operation::DocsGet,
        [readDoc](const CommandArgs&) { return readDoc(); });

    bus.registerCommand(Operation::DocsInspect,
        [&scene, state, docVersionStr](const CommandArgs&) -> CommandResult {
            const auto& d = scene.documentation();
            const size_t u16Len = SceneDocStore::utf16CodeUnitCount(d.text());
            const bool exists = !SceneDocStore::isWhitespaceOnly(d.text());
            const std::string_view text = d.text();
            const auto refs = doc::references(text);
            auto data = reply::object(11);
            reply::field(data, "version", docVersionStr());
            reply::field(data, "revision", d.revision());
            reply::field(data, "present", !text.empty());
            reply::field(data, "exists", exists);
            reply::field(data, "length", u16Len);
            reply::field(data, "bytes", text.size());
            reply::field(data, "utf16Units", u16Len);
            reply::field(data, "maxUtf16Units", SceneDocStore::kMaxUtf16CodeUnits);
            reply::field(data, "undoDepth", d.undoDepth());
            reply::field(data, "redoDepth", d.redoDepth());
            auto& references = reply::field(data, "references", reply::array(refs.size()));
            for (const auto& ref : refs) {
                auto& row = reply::item(references, reply::object(3));
                reply::field(row, "line", ref.line);
                reply::field(row, "hash", text.substr(ref.start, ref.end - ref.start));
                const size_t owners = !ref.id ? 0u
                    : (state && state->hostAmbiguousGuids.contains(*ref.id)) ? 2u
                    : (scene.isAlive(scene.findByGuid(*ref.id)) ? 1u : 0u);
                reply::field(row, "status", doc::referenceStatus(ref.id.has_value(), owners));
            }
            return CommandResult::data(std::move(data));
        });

    bus.registerCommand(Operation::DocsReplace,
        [&scene, staleDoc, docConflict, writeDoc](const CommandArgs& args) -> CommandResult {
            if (staleDoc(args)) return docConflict;
            const i64 start = *CommandBus::getArg<i64>(args, "start");
            const i64 end = *CommandBus::getArg<i64>(args, "end");
            const auto& expected = *CommandBus::getArg<std::string>(args, "expected");
            const auto& added = *CommandBus::getArg<std::string>(args, "text");
            auto cur = hash::utf16Units(scene.documentation().text());
            const auto status = start < 0 || end < start || end > doc::limit || static_cast<u64>(expected.size()) > 3ull * doc::limit
                ? doc::Edit::Conflict
                : doc::replacement(cur, static_cast<u32>(start), static_cast<u32>(end),
                                   hash::utf16Units(expected), SceneDocStore::utf16CodeUnitCount(added));
            if (status == doc::Edit::TooLong)
                return {false, "Documentation offset exceeds uint32", {}, "INVALID_ARGUMENT"};
            if (status == doc::Edit::Split)
                return {false, "Replacement splits a Unicode surrogate pair", {}, "INVALID_ARGUMENT"};
            if (status != doc::Edit::Ok)
                return {false, "Documentation replacement precondition failed", {}, "CONFLICT"};
            const auto units = hash::utf16Units(added);
            cur.erase(cur.begin() + start, cur.begin() + end);
            cur.insert(cur.begin() + start, units.begin(), units.end());
            std::string updated = hash::fromUtf16(cur);
            return writeDoc(std::move(updated));
        });

    bus.registerCommand(Operation::DocsSearch,
        [&scene, docVersionStr](const CommandArgs& args) -> CommandResult {
            const std::string& q = *CommandBus::getArg<std::string>(args, "query");
            if (q.empty()) return {false, "Search query must not be empty"};
            auto query = hash::utf16Units(q);
            auto matches = doc::search(hash::utf16Units(scene.documentation().text()), query);
            auto data = reply::object(3);
            reply::field(data, "version", docVersionStr());
            reply::field(data, "matches", reply::array());
            reply::field(data, "truncated", false);
            auto result = CommandResult::data(std::move(data));
            result.value->bind(result.value->root, "matches", std::move(matches),
                [width = query.size()](u32 at, FrameValue& row) {
                    row.kind = FrameValue::Kind::Object;
                    row.objectVal.clear();
                    reply::field(row, "start", at);
                    reply::field(row, "end", at + width);
                });
            return result;
        });

    bus.registerCommand(Operation::DocsUpdate,
        [staleDoc, docConflict, writeDoc](const CommandArgs& args) -> CommandResult {
            if (staleDoc(args)) return docConflict;
            return writeDoc(*CommandBus::getArg<std::string>(args, "text"));
        });
}

void registerCorePluginsReadOnly(CommandBus& bus, const std::shared_ptr<FrameAiSessionState>& state) {
    bus.registerCommand(Operation::PluginsList,
        [state](const CommandArgs&) -> CommandResult {
            if (state->effects) {
                return suspendForHostEffect(*state);
            }
            return CommandResult::data(state->plugins->listValue(false));
        });

    bus.registerCommand(Operation::PluginsDescribe,
        [state](const CommandArgs& args) -> CommandResult {
            const std::string& pid = *CommandBus::getArg<std::string>(args, "plugin");
            if (state->effects) {
                return suspendForHostEffect(*state, reply::record({{"plugin", pid}}));
            }
            if (!state->plugins->find(pid)) return {false, "Plugin not found: " + pid};
            return CommandResult::data(state->plugins->describeValue(pid));
        });
}

void registerViewAndDiagnostics(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto readDouble = makeReadDouble();

    // =========================================================================
    // 9. View & Render (12 canonical tools — exact Web schemas; GPU overrides in main.cpp)
    // =========================================================================
    bus.registerCommand(Operation::ViewPick,
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            const f64 x = readDouble(args, "x", 0.0);
            const f64 y = readDouble(args, "y", 0.0);
            if (!std::isfinite(x) || !std::isfinite(y)) return {false, "x and y must be finite"};
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 rSlot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(rSlot)) {
                    if (!rep->ok) {
                        return {false, rep->errorMessage.empty() ? "Viewport pick failed" : rep->errorMessage,
                                {}, staticErrorCode(rep->errorCode)};
                    }
                    EntityId hitId = EntityId::invalid();
                    if (const auto* idF = rep->data.findKey("id"); idF && idF->kind == FrameValue::Kind::String) {
                        if (auto g = Guid128::fromHex(idF->strVal)) hitId = scene.findByGuid(*g);
                    }
                    return CommandResult::data(std::move(rep->data), hitId);
                }
                fx->queueRequest(rSlot, reply::record({
                    {"x", x}, {"y", y}, {"view", state->activeViewIndex}
                }));
                return CommandResult::suspendForHostEffects();
            }
            const ScreenPickResult pick = pickSceneAtScreenPx(scene, meshes, *state, x, y, SplinePick::Navigation);
            if (!pick.hit || !pick.ownerId.isValid() || !scene.isAlive(pick.ownerId)) {
                return CommandResult::data(reply::record({{"hit", false}, {"point", nullptr},
                    {"entity", nullptr}, {"id", nullptr}}));
            }
            return CommandResult::data(reply::record({{"hit", true}, {"entity", pick.ownerId.raw},
                {"id", scene.guids()[scene.toDense(pick.ownerId)].toHex()},
                {"point", reply::xyz(pick.worldPos * 1000.0)}}), pick.ownerId);
        });

    bus.registerCommand(Operation::ViewProject,
        [&scene, state](const CommandArgs& args) -> CommandResult {
            const Vec3d point = *CommandBus::getArg<Vec3d>(args, "point");
            if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
                return {false, "point must be finite", {}, "INVALID_ARGUMENT"};
            const auto* id = CommandBus::getArg<EntityId>(args, "id");
            if (id && (!id->isValid() || !scene.isAlive(*id))) return {false, "Entity not alive"};

            ProjectedPoint proj;
            f64 width, height;
            editor::PackedFrame world{};
            if (auto* host = state->effects) {
                // The CSS rectangle, evaluated pose and camera belong to the
                // live canvas (including detached views and temporary drags).
                const auto slot = host->nextRequestSlot();
                auto* read = host->replyFor(slot);
                if (!read) {
                    host->queueRequest(slot, id ? FrameValue::makeString(scene.guids()[scene.toDense(*id)].toHex())
                                                : FrameValue{});
                    return CommandResult::suspendForHostEffects();
                }
                if (!read->ok) return finishHostReply(*read);
                struct CanvasView {
                    f64 kind, yaw, pitch, roll, fov, zoom, panX, panY;
                    Vec3d orbit, center;
                    f64 scale, left, top, width, height, precise;
                    Vec3d eye;
                } v;
                static_assert(sizeof(v) == 23 * sizeof(f64) && sizeof(Mat4d) == 16 * sizeof(f64));
                const auto& data = read->blob;
                if (data.size() != sizeof(v) + (id ? sizeof(Mat4d) : 0u))
                    return {false, "Invalid projection data", {}, "INVALID_ARGUMENT"};
                std::memcpy(&v, data.data(), sizeof(v));
                if (!std::ranges::all_of(std::bit_cast<std::array<f64, 23>>(v), [](f64 x){ return std::isfinite(x); }) ||
                    v.kind < 0 || v.kind > 3 || v.kind != std::trunc(v.kind) ||
                    !(v.scale > 0) || !(v.zoom > 0) || (v.precise != 0 && v.precise != 1))
                    return {false, "Invalid projection view", {}, "INVALID_ARGUMENT"};
                if (id) {
                    Mat4d pose;
                    std::memcpy(&pose, data.data() + sizeof(v), sizeof(pose));
                    if (!pose.finite())
                        return {false, "Invalid object pose", {}, "INVALID_ARGUMENT"};
                    world = pose.packedAffine();
                }
                const auto kind = static_cast<u8>(v.kind);
                const auto basis = view::computeViewBasis(kind, v.yaw, v.pitch, v.roll);
                const Vec3d eye = kind || !v.precise
                    ? basis.positionMm(v.panX, v.panY, v.orbit, v.center, v.scale) : v.eye;
                const f64 lens = kind ? 1.0 / (v.zoom * v.scale) : std::tan(v.fov * std::numbers::pi / 360.0);
                width = std::max(v.width, 1.0);
                height = std::max(v.height, 1.0);
                proj = projectPointMm(id ? world.data() : nullptr, point, kind != 0, eye,
                    basis.right, basis.up, basis.forward, lens, v.left, v.top, width, height, false, 0);
            } else {
                if (id) {
                    refreshTransforms(scene, *state);
                    world = scene.worldFrames()[scene.toDense(*id)].packedMm();
                }
                const auto [cam, vw, vh] = activePane(*state);
                width = vw;
                height = vh;
                proj = cam.projectWorldMmToScreen(id ? world.data() : nullptr, point, vw, vh, false);
            }
            if (!std::isfinite(proj.worldMm.x) || !std::isfinite(proj.worldMm.y) || !std::isfinite(proj.worldMm.z))
                return {false, "Projected point is not finite"};
            const bool visible = proj.visible && std::isfinite(proj.screen.x) && std::isfinite(proj.screen.y);
            return CommandResult::fields({{"point", reply::xyz(proj.worldMm)},
                {"screen", visible ? reply::numbers(proj.screen.x, proj.screen.y) : FrameValue{}},
                {"visible", visible}, {"viewport", reply::numbers(width, height)}});
        });

    auto hostView = [state]() -> const HostViewRuntime* {
        return (state && state->viewport.view && state->viewport.view->activeViewIndex)
            ? state->viewport.view.get() : nullptr;
    };
    auto hostRender = [state]() -> const HostRenderRuntime* {
        return (state && state->viewport.render && state->viewport.render->start)
            ? state->viewport.render.get() : nullptr;
    };
    auto parsePixelPoints = [](const CommandArgs& args, std::vector<std::array<f64, 2>>& outPts) -> bool {
        outPts.clear();
        const ValueArgument input{args, "points"};
        if (!input || input.value().kind != FrameValue::Kind::Array) return false;
        const auto& pts = input.value().arrayVal;
        outPts.reserve(pts.size());
        for (const auto& pt : pts) {
            if (pt.kind != FrameValue::Kind::Array || pt.arrayVal.size() != 2u) return false;
            if (!pt.arrayVal[0].isNumber() || !pt.arrayVal[1].isNumber()) return false;
            outPts.push_back({pt.arrayVal[0].asNumber(), pt.arrayVal[1].asNumber()});
        }
        return true;
    };
    auto buildPixelReply = [](const HostPixelSampleResult& res, bool rendered, bool linear) -> CommandResult {
        if (!res.ok) {
            return {false, res.error.empty() ? "Pixel readback failed" : res.error, {}, res.errorCode};
        }
        const auto summary = diag::summarizePixelProbe(res.rgba, rendered, linear);
        auto result = CommandResult::fields({{rendered ? "sampled" : "available", true},
            {"width", res.width}, {"height", res.height},
            {"pixels", reply::array()}, {"colors", reply::array()}});
        auto& data = *result.value;
        if (linear) reply::field(data.root, "samples", res.samples);
        if (rendered) reply::field(data.root, "meanLuma", summary.meanLuma);
        else reply::field(data.root, "nonBackgroundPixels", summary.nonBackgroundPixels);
        auto xs = std::make_shared<std::vector<u32>>(res.xs);
        auto ys = std::make_shared<std::vector<u32>>(res.ys);
        auto rgba = std::make_shared<std::vector<std::array<f64, 4>>>(res.rgba);
        data.view("pixels", rgba->size(), [xs, ys, rgba](size_t i, auto& row) {
            row = reply::record({{"x", (*xs)[i]}, {"y", (*ys)[i]}, {"rgba", reply::list((*rgba)[i])}});
        });
        data.view("colors", rgba->size(), [rgba](size_t i, auto& row) {
            row = reply::list((*rgba)[i]);
        });
        return result;
    };

    bus.registerCommand(Operation::ViewSet,
        [&scene, meshes, state, hostView](const CommandArgs& args) -> CommandResult {
            auto* host = meshes ? nullptr : state->effects;
            const auto* hv = hostView();
            const auto* index = CommandBus::getArg<i64>(args, "index");
            view::ViewSetContext ctx{};
            u32 publishSlot = 0u;
            if (host) {
                const auto readSlot = host->nextRequestSlot();
                auto* read = host->replyFor(readSlot);
                if (!read) {
                    host->readViewState(readSlot, index ? *index : -1);
                    return CommandResult::suspendForHostEffects();
                }
                if (!read->ok) return finishHostReply(*read);
                publishSlot = host->nextRequestSlot();
                if (auto* done = host->replyFor(publishSlot)) return finishHostReply(*done);
                const auto& v = read->data;
                const auto active = v.getNumber("index", -1);
                if (active < 0 || active > UINT32_MAX || std::trunc(active) != active)
                    return {false, "Invalid active view", {}, "INVALID_ARGUMENT"};
                ctx.currentIndex = static_cast<u32>(active);
                ctx.requestedDetachedOpen = v.getBool("open");
                ctx.mainNavOwnedByAnimation = v.getBool("locked");
                ctx.currentSnap = v.getBool("snap");
                ctx.currentQuantize = v.getBool("quantize");
                ctx.currentPivot = v.getBool("pivot");
                ctx.currentUv = v.getBool("uv");
            } else {
                ctx.currentIndex = hv ? hv->activeViewIndex() : state->activeViewIndex;
                ctx.requestedDetachedOpen = index && *index >= 4 && *index <= UINT32_MAX &&
                    hv && hv->isDetachedOpen && hv->isDetachedOpen(static_cast<u32>(*index));
                ctx.mainNavOwnedByAnimation = scene.isCameraNavigationOwnedByAnimation(scene.firstEnabledCamera());
                ctx.currentSnap = hv && hv->isSnapEnabled ? hv->isSnapEnabled() : state->snapEnabled;
                ctx.currentQuantize = hv && hv->isQuantizeEnabled ? hv->isQuantizeEnabled() : state->quantizeEnabled;
                ctx.currentPivot = hv && hv->isPivotEdit ? hv->isPivotEdit() : state->pivotEdit;
                ctx.currentUv = hv && hv->isUvProjection ? hv->isUvProjection() : state->uvProjection;
            }

            view::ViewSetRequest req{};
            if (index) {
                req.presentMask |= view::kViewHasIndex;
                req.index = *index;
            }
            if (const auto* sg = CommandBus::getArg<bool>(args, "single")) {
                req.presentMask |= view::kViewHasSingle;
                req.single = *sg;
            }
            const auto* camVec = CommandBus::getArg<std::vector<f64>>(args, "camera");
            if (args.contains("camera")) {
                req.presentMask |= view::kViewHasCamera;
                if (camVec) req.camera = *camVec;
            }
            if (const auto* s = CommandBus::getArg<std::string>(args, "shading")) {
                req.presentMask |= view::kViewHasShading;
                req.shading = *s;
            }
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) {
                req.presentMask |= view::kViewHasMode;
                req.mode = *m;
            }
            if (const auto* c = CommandBus::getArg<std::string>(args, "coordinates"); c && !c->empty()) {
                req.presentMask |= view::kViewHasCoordinates;
                req.coordinates = *c;
            }
            if (const auto* sn = CommandBus::getArg<bool>(args, "snap")) {
                req.presentMask |= view::kViewHasSnap;
                req.snap = *sn;
            }
            if (const auto* qn = CommandBus::getArg<bool>(args, "quantize")) {
                req.presentMask |= view::kViewHasQuantize;
                req.quantize = *qn;
            }
            if (const auto* pv = CommandBus::getArg<bool>(args, "pivot")) {
                req.presentMask |= view::kViewHasPivot;
                req.pivot = *pv;
            }
            if (const auto* uv = CommandBus::getArg<bool>(args, "uv")) {
                req.presentMask |= view::kViewHasUv;
                req.uv = *uv;
            }
            const auto* focus = CommandBus::getArg<EntityId>(args, "focus");
            if (focus && focus->isValid()) {
                if (!scene.isAlive(*focus)) return {false, "Unknown focus target", {}, "NOT_FOUND"};
                req.presentMask |= view::kViewHasFocus;
            }
            if (const auto* fs = CommandBus::getArg<bool>(args, "focusSelection"); fs && *fs)
                req.presentMask |= view::kViewHasFocusSelection;

            view::ViewSetPlan plan{};
            std::string planErr;
            const auto planSt = view::planViewSet(req, ctx, plan, planErr);
            if (planSt != view::ViewStatus::Ok) {
                return {false, planErr, {}, planSt == view::ViewStatus::Busy ? "BUSY" : "INVALID_ARGUMENT"};
            }

            const auto mask = plan.applyMask;
            if (host) {
                auto out = FrameValue::makeObject();
                if (mask & view::kViewHasIndex) out.set("index", FrameValue::makeInt(plan.targetIndex));
                if (mask & view::kViewHasSingle) out.set("single", FrameValue::makeBool(plan.single));
                if (mask & view::kViewHasCamera) {
                    auto v = FrameValue::makeArray();
                    v.arrayVal.reserve(req.camera.size());
                    for (f64 value : req.camera) v.arrayVal.push_back(FrameValue::makeNumber(value));
                    out.set("camera", std::move(v));
                    if (plan.targetIndex >= 4u) out.set("detached", FrameValue::makeInt(plan.targetIndex));
                }
                if (mask & view::kViewHasShading)
                    out.set("shading", FrameValue::makeString(std::string(view::shadingToken(plan.shadingHash))));
                if (mask & view::kViewHasMode)
                    out.set("mode", FrameValue::makeString(std::string(comp_sel::modeName(static_cast<comp_sel::Mode>(plan.modeCode)))));
                if (mask & view::kViewHasCoordinates)
                    out.set("coordinates", FrameValue::makeString(plan.coordsCode ? "object" : "world"));
                if (mask & (view::kViewHasSnap | view::kViewHasQuantize)) {
                    out.set("snap", FrameValue::makeBool(plan.finalSnap));
                    out.set("quantize", FrameValue::makeBool(plan.finalQuantize));
                }
                if (mask & (view::kViewHasPivot | view::kViewHasUv)) out.set("pivot", FrameValue::makeBool(plan.finalPivot));
                if (mask & view::kViewHasUv) out.set("uv", FrameValue::makeBool(plan.finalUv));
                if (mask & view::kViewHasFocus)
                    out.set("focus", FrameValue::makeString(scene.guids()[scene.toDense(*focus)].toHex()));
                if (mask & view::kViewHasFocusSelection) out.set("focusSelection", FrameValue::makeBool(true));
                host->queueRequest(publishSlot, std::move(out));
                return CommandResult::suspendForHostEffects();
            }

            auto frameEntities = [&](ViewportCamera& camera, std::span<const EntityId> targets) {
                if (targets.empty()) return false;
                refreshTransforms(scene, *state);
                Aabb3f box{};
                auto expandMesh = [&](u32 meshIndex, const Mat4d& world) {
                    if (!meshes || meshIndex >= meshes->size() || (*meshes)[meshIndex].positions.empty()) return false;
                    for (const Vec3f& p : (*meshes)[meshIndex].positions)
                        box.expand(world.transformPoint({p.x, p.y, p.z}).toFloat());
                    return true;
                };
                auto expandEntity = [&](EntityId eid) {
                    if (!scene.isAlive(eid)) return;
                    const u32 sl = scene.toDense(eid);
                    const Mat4d wm = scene.placedEntityWorld(eid, scene.worldTransforms()[sl]);
                    const u32 mi = scene.meshIndices()[sl];
                    if (expandMesh(mi, wm)) return;
                    if (const auto* sd = scene.splineData(eid); sd && !sd->cage.vertices.empty()) {
                        for (const auto& sv : sd->cage.vertices) {
                            box.expand(wm.transformPoint(sv.pos).toFloat());
                        }
                    } else if (mi != kInvalidU32) {
                        const BoundingSphere4f sp = scene.localSpheres()[sl];
                        const Vec3f c = wm.transformPoint({sp.x, sp.y, sp.z}).toFloat();
                        const f32 r = std::max(sp.r, 0.05f);
                        box.expand({c.x - r, c.y - r, c.z - r});
                        box.expand({c.x + r, c.y + r, c.z + r});
                    }
                };
                for (EntityId root : targets) {
                    if (!root.isValid() || !scene.isAlive(root)) continue;
                    const EntityKind gk = scene.kinds()[scene.toDense(root)];
                    if (gk == EntityKind::Instance || gk == EntityKind::Symmetry || gk == EntityKind::Cloner) {
                        std::vector<EvaluatedOccurrence> occs;
                        if (scene.collectGeneratorOccurrencesFor(root, occs, true)) {
                            for (const auto& o : occs) expandMesh(o.meshIndex, o.world);
                        }
                    }
                    const auto sub = scene.subtreeOf(root);
                    for (EntityId eid : sub) expandEntity(eid);
                    if (box.min.x > box.max.x) {
                        const u32 sl = scene.toDense(root);
                        const Vec3f c = scene.worldTransforms()[sl].translationVec().toFloat();
                        const f32 r = 0.05f;
                        box.expand({c.x - r, c.y - r, c.z - r});
                        box.expand({c.x + r, c.y + r, c.z + r});
                    }
                }
                if (box.min.x > box.max.x) return false;
                camera.frameBounds(box);
                return true;
            };

            if (hv) {
                if (mask & view::kViewHasCamera) {
                    const bool applyMain = plan.targetIndex < 4u;
                    ViewportCamera* camDst = hv->perspectiveForCameraApply ? hv->perspectiveForCameraApply(plan.targetIndex) : nullptr;
                    if (!camDst) return {false, "Active camera unavailable"};
                    const auto applied = applyViewCamera(scene, *camVec, *camDst, applyMain);
                    if (!applied.ok) return applied;
                    if (hv->onCameraApplied) hv->onCameraApplied(applyMain);
                }
                if ((mask & view::kViewHasIndex) && hv->setActiveViewIndex) {
                    hv->setActiveViewIndex(plan.targetIndex);
                }
                if ((mask & view::kViewHasSingle) && hv->setSingleView) {
                    hv->setSingleView(plan.single);
                }
                if (mask & view::kViewHasShading) {
                    if (hv->setActiveSavedShading) hv->setActiveSavedShading(plan.shadingSaved);
                }
                if (mask & view::kViewHasMode) {
                    applyLiveModeSwitch(scene, meshes, state, static_cast<comp_sel::Mode>(plan.modeCode));
                }
                if ((mask & view::kViewHasCoordinates) && hv->setCoordinates) {
                    hv->setCoordinates(plan.coordsCode == 1u);
                }
                if ((mask & (view::kViewHasSnap | view::kViewHasQuantize | view::kViewHasPivot | view::kViewHasUv)) &&
                    hv->setTransformFlags) {
                    hv->setTransformFlags(plan.finalSnap, plan.finalQuantize, plan.finalPivot);
                }
                if ((mask & view::kViewHasUv) && hv->setUvProjection) {
                    hv->setUvProjection(plan.finalUv);
                }
                ViewportCamera* targetCam = hv->activeTargetCamera ? hv->activeTargetCamera() : nullptr;
                if (targetCam) {
                    if (mask & view::kViewHasFocus) {
                        frameEntities(*targetCam, {focus, 1});
                    } else if ((mask & view::kViewHasFocusSelection) && hv->frameSelectionOrScene) {
                        hv->frameSelectionOrScene();
                    }
                    u32 vpW = 1440u, vpH = 860u;
                    if (hv->activeViewportSize) hv->activeViewportSize(vpW, vpH);
                    targetCam->updateMatrices(static_cast<f32>(std::max(vpW, 1u)) / static_cast<f32>(std::max(vpH, 1u)), scene.gpuOrigin());
                }
                const u8 activeShadeCode = hv->activeSavedShading ? hv->activeSavedShading() : scene.savedShadingMode();
                const u32 reportedIdx = hv->activeViewIndex();
                const bool reportedSingle = hv->isSingleView ? hv->isSingleView() : scene.savedSingleView();
                hash::CameraRecord record;
                if (reportedIdx >= 4 && hv->activeDetachedCameraRecord) {
                    hv->activeDetachedCameraRecord(record.data);
                    record.count = record.data.size();
                } else record = hash::cameraRecord(scene, state->perspective());
                const auto camArr = record.values();
                return CommandResult::fields({{"index", reportedIdx}, {"single", reportedSingle},
                    {"shading", view::shadingTokenFromSaved(activeShadeCode)}, {"mode", getLiveSelectionMode(state)},
                    {"camera", reply::list(camArr)}});
            }

            // Headless / bridge viewport path (preserves C-47 / U3H-08 getActive/setActive host sync)
            if (state->viewport.getActive) {
                ViewportCamera live{};
                u32 lw = state->activeViewW, lh = state->activeViewH;
                if (state->viewport.getActive(live, lw, lh)) {
                    state->activeViewW = std::max(lw, 1u);
                    state->activeViewH = std::max(lh, 1u);
                    if (state->activeViewIndex < 4u) state->viewCams[state->activeViewIndex] = live;
                    state->activeViewCam = live;
                }
            }

            bool cameraOrViewChanged = false;
            std::optional<u32> newIndex = (mask & view::kViewHasIndex)
                ? std::optional<u32>(plan.targetIndex) : std::nullopt;
            if (mask & view::kViewHasCamera) {
                const auto applied = applyViewCamera(scene, *camVec, state->viewCams[0], true);
                if (!applied.ok) return applied;
                cameraOrViewChanged = true;
                const auto& supplied = scene.savedHashCamera();
                if (supplied.size() >= 23) {
                    for (u32 vi = 1u; vi < 4u; ++vi) {
                        ViewportCamera::applyHashOrthoView(supplied, vi, state->viewCams[vi]);
                    }
                }
                if (!newIndex) newIndex = scene.savedActiveViewIndex();
                state->activeViewSingle = scene.savedSingleView();
            }
            if (newIndex) {
                state->activeViewIndex = *newIndex;
                scene.setSavedActiveViewIndex(static_cast<u8>(*newIndex));
                cameraOrViewChanged = true;
            }
            if (cameraOrViewChanged) {
                state->activeViewCam = state->viewCams[state->activeViewIndex];
            }
            if (mask & view::kViewHasSingle) {
                state->activeViewSingle = plan.single;
                scene.setSavedSingleView(plan.single);
            }
            if (mask & view::kViewHasShading) {
                scene.setSavedViewShading(static_cast<u8>(state->activeViewIndex), plan.shadingSaved);
            }
            if (mask & view::kViewHasMode) {
                applyLiveModeSwitch(scene, meshes, state, static_cast<comp_sel::Mode>(plan.modeCode));
            }
            if (mask & view::kViewHasCoordinates) {
                state->coordSpace = (plan.coordsCode == 1u) ? "object" : "world";
            }
            state->pivotEdit       = plan.finalPivot;
            state->quantizeEnabled = plan.finalQuantize;
            state->snapEnabled     = plan.finalSnap;
            state->uvProjection    = plan.finalUv;

            if (mask & view::kViewHasFocus) {
                cameraOrViewChanged |= frameEntities(state->activeViewCam, {focus, 1});
            } else if (mask & view::kViewHasFocusSelection) {
                cameraOrViewChanged |= frameEntities(state->activeViewCam, scene.selectedEntities());
            }
            if (cameraOrViewChanged) {
                state->activeViewCam.updateMatrices(static_cast<f32>(state->activeViewW) / static_cast<f32>(state->activeViewH), scene.gpuOrigin());
                state->viewCams[state->activeViewIndex] = state->activeViewCam;
                if (state->viewport.setActive) state->viewport.setActive(state->activeViewCam);
            }
            ++state->viewRevision;
            const auto record = hash::cameraRecord(scene, state->perspective());
            const auto camArr = record.values();
            const auto shadeTok = view::shadingTokenFromSaved(scene.savedViewShading(static_cast<u8>(state->activeViewIndex)));
            const std::string modeTok = getLiveSelectionMode(state);

            return CommandResult::fields({{"index", state->activeViewIndex}, {"single", state->activeViewSingle},
                {"shading", shadeTok},
                {"mode", modeTok}, {"camera", reply::list(camArr)}});
        });

    bus.registerCommand(Operation::ViewSolo,
        [&scene](const CommandArgs& args) -> CommandResult {
            const bool en = *CommandBus::getArg<bool>(args, "enabled");
            const auto sel = en ? scene.selectedEntities() : std::vector<EntityId>{};
            const auto st = scene.setSolo(en, sel);
            if (st == editor::solo::Status::EmptySelection) {
                return {false, "Select object(s) to solo", {}, "INVALID_ARGUMENT"};
            }
            return CommandResult::fields({{"enabled", scene.isIsolated()}});
        });

    auto listViews = [hostView, state](std::optional<u32> opened = {}) -> CommandResult {
        const auto* hv = hostView();
        std::vector<HostViewRecord> rows;
        if (hv && hv->viewRows) {
            rows = hv->viewRows();
        } else {
            for (u32 i = 0; i < state->viewCams.size(); ++i) {
                const bool active = i == state->activeViewIndex;
                auto& row = rows.emplace_back(HostViewRecord{i, i, 0, 0, state->activeViewSingle, active,
                                                             active || !state->activeViewSingle});
                const auto values = state->viewCams[i].toWebHashCameraArray();
                std::copy_n(values.begin(), row.camera.size(), row.camera.begin());
            }
        }
        static constexpr const char* names[] = {"Perspective", "Top", "Right", "Front"};
        auto views = reply::array(rows.size());
        u32 current = 0, count = 0, slot = 0;
        for (const auto& e : rows) {
            const bool separate = e.index >= 4;
            if (e.active) current = e.index;
            if (e.window == e.index && separate) ++count;
            if (opened && e.window == *opened) slot = e.placement;
            auto item = reply::record({{"index", e.index}, {"kind", e.kind}, {"projection", e.kind},
                {"name", names[e.kind]}, {"single", e.single}, {"active", e.active}, {"visible", e.visible},
                {"ready", true}, {"separate", separate}, {"detached", separate},
                {"slot", separate ? e.placement + 1 : 0}, {"shading", view::shadingTokenFromSaved(e.shading)},
                {"camera", reply::list(e.camera)}});
            if (separate) {
                reply::field(item, "window", e.window);
                reply::field(item, "placementSlot", e.placement);
            } else {
                reply::field(item, "window", nullptr);
                reply::field(item, "placementSlot", nullptr);
            }
            reply::item(views, std::move(item));
        }
        auto result = reply::record({{"sharedScene", true}, {"sharedDevice", true}, {"active", current},
            {"views", std::move(views)}, {"windows", count}, {"pending", reply::array()}});
        if (opened) {
            reply::field(result, "opened", *opened);
            reply::field(result, "index", *opened);
            reply::field(result, "slot", slot + 1);
        }
        return CommandResult::data(std::move(result));
    };

    bus.registerCommand(Operation::ViewWindow,
        [state, hostView, listViews](const CommandArgs& args) -> CommandResult {
            const i64 idx = *CommandBus::getArg<i64>(args, "index");
            const auto& act = *CommandBus::getArg<std::string>(args, "action");
            const bool opening = act == "open";
            if (idx < 0 || idx > UINT32_MAX || opening != (idx < 4) ||
                (!opening && act != "close" && act != "focus"))
                return {false, "Invalid viewport window request", {}, "INVALID_ARGUMENT"};
            if (state->effects)
                return suspendForHostEffect(*state, reply::record({{"action", act}, {"index", idx}}));
            const auto* hv = hostView();
            if (!hv || !hv->openWindow || !hv->closeWindow || !hv->focusWindow)
                return {false, "Viewport window host unavailable", {}, "UNAVAILABLE"};
            const u32 index = static_cast<u32>(idx);
            if (opening) {
                u32 opened = 0;
                if (!hv->openWindow(index, opened))
                    return {false, "Viewport creation failed", {}, "UNAVAILABLE"};
                ++state->viewRevision;
                return listViews(opened);
            }
            if (!(act == "close" ? hv->closeWindow(index) : hv->focusWindow(index)))
                return {false, "Invalid view instance", {}, "INVALID_ARGUMENT"};
            ++state->viewRevision;
            auto result = listViews();
            reply::field(result.value->root, "index", index);
            return result;
        });

    bus.registerCommand(Operation::ViewWindows,
        [state, listViews](const CommandArgs&) -> CommandResult {
            if (state->effects) return suspendForHostEffect(*state);
            return listViews();
        });

    bus.registerCommand(Operation::RenderStart,
        [state, hostRender](const CommandArgs&) -> CommandResult {
            if (const auto* hr = hostRender()) {
                const auto out = hr->start();
                if (!out.ok) return {false, out.error.empty() ? "Camera render failed. Check resolution and available GPU memory" : out.error};
                return CommandResult::fields({{"running", out.running}, {"ready", true}, {"visible", out.visible},
                    {"samples", out.samples}, {"width", out.width}, {"height", out.height}, {"dxr", out.dxr}});
            }
            if (state->effects) {
                auto* fx = state->effects;
                const u32 slot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(slot)) {
                    if (rep->ok) {
                        const auto* running = rep->data.findKey("running");
                        state->renderRunning = (running && running->kind == FrameValue::Kind::Bool) ? running->boolVal : true;
                    }
                    return finishHostReply(*rep);
                }
                fx->queueRequest(slot, hash::FrameValue::makeObject());
                return CommandResult::suspendForHostEffects();
            }
            state->renderRunning = true;
            return CommandResult::fields({{"running", true}, {"samples", state->renderSamples}});
        });

    bus.registerCommand(Operation::RenderStop,
        [state, hostRender](const CommandArgs&) -> CommandResult {
            if (const auto* hr = hostRender()) {
                if (hr->stop) hr->stop();
                return CommandResult::fields({{"running", false}, {"visible", false}});
            }
            if (state->effects) {
                auto* fx = state->effects;
                const u32 slot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(slot)) {
                    if (rep->ok) {
                        const auto* running = rep->data.findKey("running");
                        state->renderRunning = (running && running->kind == FrameValue::Kind::Bool) ? running->boolVal : false;
                    }
                    return finishHostReply(*rep);
                }
                fx->queueRequest(slot, hash::FrameValue::makeObject());
                return CommandResult::suspendForHostEffects();
            }
            state->renderRunning = false;
            return CommandResult::fields({{"running", false}, {"visible", false}});
        });

    bus.registerCommand(Operation::RenderInspect,
        [&scene, state, hostRender](const CommandArgs&) -> CommandResult {
            if (const auto* hr = hostRender(); hr && hr->inspect) {
                const auto st = hr->inspect();
                render_cfg::RenderPhaseInput pin{};
                pin.isPathTracer   = st.dxr;
                pin.hasCamera      = scene.firstEnabledCamera().isValid();
                pin.previewActive  = st.visible;
                pin.hasOutputImage = st.hasImage;
                pin.outputSamples  = st.samples;
                pin.targetSamples  = std::max(1u, st.samples);
                const auto summary = render_cfg::computeRenderPhase(pin);
                return CommandResult::fields({{"running", st.running}, {"visible", st.visible},
                    {"hasImage", st.hasImage}, {"sharedDevice", st.sharedDevice},
                    {"phase", render_cfg::renderPhaseName(summary.phase)}, {"progress", summary.progress},
                    {"samples", st.samples}, {"width", st.width}, {"height", st.height},
                    {"renderer", st.dxr ? "Path tracer" : "Viewport"},
                    {"shadingMode", static_cast<u32>(scene.savedShadingMode())}});
            }
            if (state->effects) {
                return suspendForHostEffect(*state);
            }
            return CommandResult::fields({{"running", state->renderRunning}, {"samples", state->renderSamples},
                {"shadingMode", static_cast<u32>(scene.savedShadingMode())}});
        });

    bus.registerCommand(Operation::RenderExport,
        [&scene, state, hostRender](const CommandArgs& args) -> CommandResult {
            const std::string& k = *CommandBus::getArg<std::string>(args, "kind");
            render_cfg::RenderExportKind ek{};
            if (!render_cfg::parseRenderExportKind(k, state->effects == nullptr, ek)) {
                return {false, "Invalid render.export kind: " + k, {}, "INVALID_ARGUMENT"};
            }
            if (const auto* hr = hostRender(); hr && hr->exportImage) {
                const std::string_view canonicalKind =
                    (ek == render_cfg::RenderExportKind::View) ? "view" :
                    (ek == render_cfg::RenderExportKind::Image) ? "image" :
                    (ek == render_cfg::RenderExportKind::Video) ? "video" :
                    (ek == render_cfg::RenderExportKind::Sequence) ? "sequence" : "png";
                const auto exp = hr->exportImage(canonicalKind);
                if (!exp.ok) return {false, exp.error.empty() ? "Camera render failed. Check resolution and available GPU memory" : exp.error};
                return CommandResult::fields({{"kind", k}, {"status", "complete"}, {"ready", true},
                    {"width", exp.width}, {"height", exp.height}, {"samples", exp.samples}, {"dxr", exp.dxr},
                    {"mime", "image/png"}, {"bytes", exp.pngBytes.size()},
                    {"dataUrl", "data:image/png;base64," + hash::encodeBase64(exp.pngBytes)}});
            }
            if (state->effects) {
                const i64* startArg = CommandBus::getArg<i64>(args, "start");
                const i64* endArg = CommandBus::getArg<i64>(args, "end");
                const bool* downloadArg = CommandBus::getArg<bool>(args, "download");
                const bool download = downloadArg ? *downloadArg : true;
                if ((startArg && *startArg < 0) || (endArg && *endArg < 0) ||
                    (startArg && endArg && *endArg < *startArg)) {
                    return {false, "Invalid Camera or render range", {}, "INVALID_ARGUMENT"};
                }
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    fx->queueRequest(querySlot, reply::record({{"phase", "query"}}));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) return finishHostReply(*queryRep);
                if (!queryRep->data.isObject()) {
                    return {false, "Invalid render.export query reply", {}, "INVALID_ARGUMENT"};
                }
                const bool hasCamera = queryRep->data.getBool("hasCamera", false);
                const bool exportBusy = queryRep->data.getBool("exportBusy", false);
                i64 timelineTotal = std::max<i64>(0, static_cast<i64>(std::llround(scene.animation().timeline().endFrame)));
                if (const auto* ttVal = queryRep->data.findKey("timelineTotal")) {
                    if (!exactNonNegI64(*ttVal, timelineTotal)) {
                        return {false, "Invalid Camera or render range", {}, "INVALID_ARGUMENT"};
                    }
                }
                const i64 startFrame = startArg ? *startArg : 0;
                const i64 endFrame = endArg ? *endArg : timelineTotal;
                if (!hasCamera || (startArg && *startArg > timelineTotal) ||
                    (endArg && *endArg > timelineTotal) || endFrame < startFrame) {
                    return {false, "Invalid Camera or render range", {}, "INVALID_ARGUMENT"};
                }
                u32 resX = 0u, resY = 0u, maxTexDim = 0u;
                const bool hasResX = queryRep->data.findKey("resX") != nullptr;
                const bool hasResY = queryRep->data.findKey("resY") != nullptr;
                if (hasResX) (void)exactNonNegU32(*queryRep->data.findKey("resX"), resX);
                if (hasResY) (void)exactNonNegU32(*queryRep->data.findKey("resY"), resY);
                if (const auto* mt = queryRep->data.findKey("maxTexDim")) (void)exactNonNegU32(*mt, maxTexDim);

                render_cfg::RenderExportPlan plan{};
                std::string planErr;
                const u32 checkResX = (hasResX || hasResY) ? resX : 1u;
                const u32 checkResY = (hasResX || hasResY) ? resY : 1u;
                const auto st = render_cfg::preflightRenderExport(
                    ek, hasCamera, exportBusy, startFrame, endFrame, timelineTotal,
                    checkResX, checkResY, maxTexDim, plan, planErr);
                if (st != view::ViewStatus::Ok) {
                    const char* code = (st == view::ViewStatus::Busy) ? "BUSY" : "INVALID_ARGUMENT";
                    return {false, planErr.empty() ? "Invalid Camera or render range" : planErr, {}, code};
                }

                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    if (!applyRep->ok) return finishHostReply(*applyRep);
                    if (!applyRep->data.isObject()) {
                        return {false, "Invalid render.export reply", {}, "COMMAND_FAILED"};
                    }
                    return finishHostReply(*applyRep);
                }
                const std::string_view canonicalKind = (ek == render_cfg::RenderExportKind::Video) ? "video" : "image";
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"kind", canonicalKind},
                    {"start", startFrame},
                    {"end", endFrame},
                    {"frameCount", static_cast<u64>(plan.frameCount)},
                    {"download", download},
                }));
                return CommandResult::suspendForHostEffects();
            }
            return CommandResult::fields({{"kind", k}, {"status", "queued"}});
        });

    bus.registerCommand(Operation::RenderPixels,
        [state, hostRender, parsePixelPoints, buildPixelReply](const CommandArgs& args) -> CommandResult {
            std::vector<std::array<f64, 2>> pts;
            if (!parsePixelPoints(args, pts)) {
                return {false, "Expected pixel coordinates", {}, "INVALID_ARGUMENT"};
            }
            const bool linear = CommandBus::getArg<bool>(args, "linear") && *CommandBus::getArg<bool>(args, "linear");
            if (const auto* hr = hostRender(); hr && hr->readRenderPixels) {
                return buildPixelReply(hr->readRenderPixels(pts, linear), true, linear);
            }
            if (state->effects) {
                for (const auto& p : pts) {
                    if (!std::isfinite(p[0]) || !std::isfinite(p[1]) ||
                        p[0] < 0.0 || p[0] > 1.0 || p[1] < 0.0 || p[1] > 1.0) {
                        return {false, "Camera coordinates must be within 0..1", {}, "INVALID_ARGUMENT"};
                    }
                }
                const i64* viewArg = CommandBus::getArg<i64>(args, "view");
                if (viewArg && (*viewArg < 0 || *viewArg > static_cast<i64>(UINT32_MAX))) {
                    return {false, "Unknown view instance", {}, "INVALID_ARGUMENT"};
                }
                auto* fx = state->effects;
                const u32 slot = fx->nextRequestSlot();
                auto* rep = fx->replyFor(slot);
                if (!rep) {
                    auto ptsVal = reply::array(pts.size());
                    for (const auto& p : pts) reply::item(ptsVal, reply::numbers(p[0], p[1]));
                    auto req = reply::record({
                        {"phase", "query"},
                        {"points", std::move(ptsVal)},
                        {"linear", linear},
                    });
                    if (viewArg) reply::field(req, "view", *viewArg);
                    fx->queueRequest(slot, std::move(req));
                    return CommandResult::suspendForHostEffects();
                }
                if (!rep->ok) return finishHostReply(*rep);
                if (!rep->data.isObject()) {
                    return {false, "Invalid render.pixels reply", {}, "INVALID_ARGUMENT"};
                }
                HostPixelSampleResult sampleRes{};
                sampleRes.ok = true;
                const auto* wVal = rep->data.findKey("width");
                const auto* hVal = rep->data.findKey("height");
                if (!wVal || !hVal || !exactNonNegU32(*wVal, sampleRes.width) || !exactNonNegU32(*hVal, sampleRes.height) ||
                    sampleRes.width == 0u || sampleRes.height == 0u) {
                    return {false, "Invalid Camera output dimensions", {}, "INVALID_ARGUMENT"};
                }
                if (const auto* sVal = rep->data.findKey("samples")) {
                    u32 spp = 0u;
                    if (!exactNonNegU32(*sVal, spp)) {
                        return {false, "Invalid Camera sample count", {}, "INVALID_ARGUMENT"};
                    }
                    sampleRes.samples = spp;
                }
                if (!unpackPixelColors(rep->data, pts.size(), sampleRes.rgba)) {
                    return {false, "Invalid Camera pixel samples", {}, "INVALID_ARGUMENT"};
                }
                PixelPlan plan{sampleRes.width, sampleRes.height};
                sampleRes.xs.resize(pts.size());
                sampleRes.ys.resize(pts.size());
                for (size_t i = 0u; i < pts.size(); ++i) {
                    u32 px = 0u, py = 0u;
                    if (!plan.place(pts[i][0], pts[i][1], true, px, py)) {
                        return {false, "Invalid Camera pixel", {}, "INVALID_ARGUMENT"};
                    }
                    sampleRes.xs[i] = px;
                    sampleRes.ys[i] = py;
                }
                return buildPixelReply(sampleRes, true, linear);
            }
            return CommandResult::fields({{"sampled", false}, {"pixels", reply::array()}, {"meanLuma", nullptr}});
        });

    // =========================================================================
    // 10. Exact Measure & Diagnostics (ALL 9 canonical tools — exact Web schemas, zero stride cap!)
    // =========================================================================
    bus.registerCommand(Operation::MeasureGap,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            auto invalid = [](std::string message) {
                return CommandResult{false, std::move(message), {}, "INVALID_ARGUMENT"};
            };
            auto parseEntitySetArg = [&](const char* key, std::vector<EntityId>& out) -> CommandResult {
                const auto it = args.find(key);
                if (it == args.end()) return invalid(std::string("Missing required parameter '") + key + "'");
                if (const auto* eid = std::get_if<EntityId>(&it->second)) {
                    out.push_back(*eid);
                } else if (const auto* list = std::get_if<std::vector<EntityId>>(&it->second)) {
                    out = *list;
                } else if (const ValueArgument input{it->second}) {
                    const auto& j = input.value();
                    if (j.kind == FrameValue::Kind::Array) {
                        out.reserve(j.arrayVal.size());
                        for (const auto& el : j.arrayVal) {
                            if (el.kind != FrameValue::Kind::String) return invalid("Expected object IDs");
                            out.push_back(resolveArgumentOwner(scene, el.strVal, true));
                            if (!out.back().isValid()) return {false, "Object not found: " + el.strVal, {}, "NOT_FOUND"};
                        }
                    } else if (const auto* s = input.literal()) {
                        out.push_back(resolveArgumentOwner(scene, *s, true));
                        if (!out.back().isValid()) return {false, "Object not found: " + *s, {}, "NOT_FOUND"};
                    }
                }
                if (out.empty()) return invalid(std::string("'") + key + "' must not be empty");
                for (EntityId e : out) if (!scene.isAlive(e)) return {false, "Object not found", {}, "NOT_FOUND"};
                return {true, {}};
            };

            std::vector<EntityId> fromIds, toIds;
            if (auto result = parseEntitySetArg("from", fromIds); !result.ok) return result;
            if (auto result = parseEntitySetArg("to", toIds); !result.ok) return result;

            clearance::ClearanceQueryOptions qOpt{};
            qOpt.sameSingleton = (fromIds.size() == 1u && toIds.size() == 1u && fromIds[0] == toIds[0]);
            if (const auto* mode = CommandBus::getArg<std::string>(args, "mode")) {
                if (const auto* error = qOpt.setMode(*mode)) return invalid(error);
            }

            if (auto it = args.find("direction"); it != args.end() && !std::holds_alternative<std::monostate>(it->second)) {
                if (const auto* vd = std::get_if<Vec3d>(&it->second)) {
                    qOpt.direction = *vd;
                    qOpt.hasDirection = true;
                } else if (const ValueArgument input{it->second}) {
                    const auto& j = input.value();
                    if (j.kind == FrameValue::Kind::Array && j.arrayVal.size() == 3u &&
                        j.arrayVal[0].kind == FrameValue::Kind::Double && j.arrayVal[1].kind == FrameValue::Kind::Double && j.arrayVal[2].kind == FrameValue::Kind::Double) {
                        qOpt.direction = {j.arrayVal[0].dblVal, j.arrayVal[1].dblVal, j.arrayVal[2].dblVal};
                        qOpt.hasDirection = true;
                    } else {
                        return invalid("direction must be a 3-number vector");
                    }
                } else {
                    return invalid("direction must be a 3-number vector");
                }
            }

            auto ingestExcludes = [&](const FrameValue* exJ, const FrameValue* epJ) {
                if (exJ && exJ->kind == FrameValue::Kind::Array) {
                    for (const auto& el : exJ->arrayVal) {
                        if (el.kind != FrameValue::Kind::String) continue;
                        const EntityId e = resolveArgumentOwner(scene, el.strVal, true);
                        qOpt.excludedIds.push_back(e.isValid() ? scene.guids()[scene.toDense(e)].toHex() : el.strVal);
                    }
                }
                if (epJ && epJ->kind == FrameValue::Kind::Array) {
                    for (const auto& el : epJ->arrayVal) {
                        if (el.kind == FrameValue::Kind::Array && el.arrayVal.size() == 2u &&
                            el.arrayVal[0].kind == FrameValue::Kind::String && el.arrayVal[1].kind == FrameValue::Kind::String) {
                            const EntityId ea = resolveArgumentOwner(scene, el.arrayVal[0].strVal, true);
                            const EntityId eb = resolveArgumentOwner(scene, el.arrayVal[1].strVal, true);
                            const std::string sa = ea.isValid() ? scene.guids()[scene.toDense(ea)].toHex() : el.arrayVal[0].strVal;
                            const std::string sb = eb.isValid() ? scene.guids()[scene.toDense(eb)].toHex() : el.arrayVal[1].strVal;
                            qOpt.excludedPairTuples.emplace_back(sa, sb);
                        } else if (el.kind == FrameValue::Kind::String) {
                            qOpt.excludedPairRaw.push_back(el.strVal);
                        }
                    }
                }
            };

            if (const ValueArgument names{args, "exclude"}) ingestExcludes(&names.value(), nullptr);
            if (const ValueArgument pairs{args, "excludePairs"}) ingestExcludes(nullptr, &pairs.value());
            if (const ValueArgument s{args, "sweep"}) {
                const auto& j = s.value();
                if (j.kind != FrameValue::Kind::Object) {
                    return invalid("sweep must be an object with min and max");
                }
                qOpt.hasSweep = true;
                const auto* mn = j.findKey("min");
                const auto* mx = j.findKey("max");
                if (!mn || mn->kind != FrameValue::Kind::Double || !mx || mx->kind != FrameValue::Kind::Double) {
                    return invalid("sweep.min and sweep.max must be finite numbers (mm)");
                }
                qOpt.travelMin = mn->dblVal;
                qOpt.travelMax = mx->dblVal;
                if (const auto* cl = j.findKey("clearance"); cl && cl->kind == FrameValue::Kind::Double) {
                    qOpt.clearanceMargin = cl->dblVal;
                }
                if (const auto* tl = j.findKey("tolerance"); tl && tl->kind == FrameValue::Kind::Double) {
                    qOpt.tolerance = tl->dblVal;
                }
                ingestExcludes(j.findKey("exclude"), j.findKey("excludePairs"));
            }

            clearance::ClearanceQueryPlan qPlan{};
            std::string qErr;
            if (clearance::planClearanceQuery(qOpt, qPlan, &qErr) != clearance::QueryPlanStatus::Ok) {
                return invalid(qErr);
            }

            const bool hasDir = qPlan.hasDirection;
            const Vec3d axisDir = qPlan.direction;
            const bool surfaces = qPlan.needSurfaces;

            refreshTransforms(scene, *state);
            std::vector<EvaluatedOccurrence> allOccs;
            scene.collectEvaluatedOccurrences(allOccs, false);
            auto guid = [&](EntityId id) { return scene.guids()[scene.toDense(id)].toHex(); };
            using clearance::PartRow;
            std::vector<PartRow> rows(scene.count());
            for (u32 slot = 0; slot < rows.size(); ++slot) {
                rows[slot].parent = scene.parentSlots()[slot];
                if (const auto* surface = scene.resolvedSplineSummary(scene.entityIds()[slot]);
                    surface && (surface->activeLod || surface->requestedLod)) {
                    rows[slot].flags |= PartRow::ReducedLod;
                }
            }
            for (const auto& occ : allOccs)
                if (const u32 slot = scene.toDense(occ.ownerId); slot < rows.size()) rows[slot].flags |= PartRow::Visible;
            for (u32 side : {0u, 1u}) {
                const auto& roots = side ? toIds : fromIds;
                for (size_t i = roots.size(); i-- > 0;)
                    rows[scene.toDense(roots[i])].roots[side] = static_cast<u32>(i);
            }
            if (!clearance::groupParts(rows)) return {false, "Invalid part hierarchy", {}, "INVALID_ARGUMENT"};
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 slot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(slot)) {
                    if (!rep->ok) return finishHostReply(*rep);
                    if (!rep->data.isObject()) {
                        return {false, "Invalid measure.gap reply", {}, "COMMAND_FAILED"};
                    }
                    return finishHostReply(*rep);
                }
                auto resolvedModeName = [](clearance::QueryMode m) -> std::string_view {
                    switch (m) {
                    case clearance::QueryMode::Projection: return "projection";
                    case clearance::QueryMode::Closest:    return "closest";
                    case clearance::QueryMode::Swept:      return "swept";
                    case clearance::QueryMode::All:
                    case clearance::QueryMode::Unset:
                    default:                               return "all";
                    }
                };
                auto fromArr = reply::array(fromIds.size());
                for (EntityId eid : fromIds) reply::item(fromArr, guid(eid));
                auto toArr = reply::array(toIds.size());
                for (EntityId eid : toIds) reply::item(toArr, guid(eid));
                u32 fromGroupCount = 0u, toGroupCount = 0u;
                for (const auto& row : rows) {
                    if (row.flags & PartRow::From) ++fromGroupCount;
                    if (row.flags & PartRow::To) ++toGroupCount;
                }
                auto exIdsArr = reply::array(qPlan.excludedIds.size());
                for (const auto& ex : qPlan.excludedIds) reply::item(exIdsArr, ex);
                auto exPairsArr = reply::array(qPlan.excludedPairs.size());
                for (const auto& ep : qPlan.excludedPairs) reply::item(exPairsArr, ep);
                auto req = reply::record({
                    {"phase", "query"},
                    {"from", std::move(fromArr)},
                    {"to", std::move(toArr)},
                    {"fromCount", fromGroupCount},
                    {"toCount", toGroupCount},
                    {"mode", resolvedModeName(qPlan.resolvedMode)},
                    {"hasDirection", qPlan.hasDirection},
                    {"wantSweep", qPlan.wantSweep},
                    {"needSurfaces", qPlan.needSurfaces},
                    {"exclude", std::move(exIdsArr)},
                    {"excludePairs", std::move(exPairsArr)},
                });
                if (qPlan.hasDirection) {
                    reply::field(req, "direction", reply::xyz(qPlan.direction));
                    reply::field(req, "projectionMat", reply::matrix(qPlan.projectionMat, 4));
                }
                if (qPlan.wantSweep) {
                    reply::field(req, "sweep", reply::record({
                        {"min", qPlan.travelMin},
                        {"max", qPlan.travelMax},
                        {"clearance", qPlan.clearanceMargin},
                        {"tolerance", qPlan.tolerance},
                    }));
                }
                fx->queueRequest(slot, std::move(req));
                return CommandResult::suspendForHostEffects();
            }
            std::vector<EntityId> fullDetail;
            if (meshes && scene.hasReducedPatchMeshes()) {
                for (u32 slot = 0; slot < rows.size(); ++slot) {
                    if (rows[slot].flags & PartRow::NeedsFullLod) fullDetail.push_back(scene.entityIds()[slot]);
                }
            }
            std::unordered_map<u32, u32> logicalCounts;
            auto gatherSet = [&](const std::vector<EntityId>& roots, u32 side, bool preflight = false) {
                MeasuredPart out;
                std::vector<std::vector<const EvaluatedOccurrence*>> groups(roots.size());
                for (const auto& occ : allOccs) {
                    const u32 slot = scene.toDense(occ.ownerId);
                    if (slot < rows.size() && rows[slot].roots[side] != kInvalidU32)
                        groups[rows[slot].roots[side]].push_back(&occ);
                }
                std::vector<clearance::ProjectionCopy> copies;
                auto appendMesh = [&](EntityId owner, EntityId source, u32 mi, const Mat4d& w, bool measure = true) {
                    if (!meshes || mi >= meshes->size() || (*meshes)[mi].positions.empty()) return;
                    if (preflight) {
                        const auto* surface = scene.resolvedSplineSummary(source);
                        if (surface && (surface->activeLod || surface->requestedLod)) fullDetail.push_back(source);
                        return;
                    }
                    const auto& cm = (*meshes)[mi];
                    auto [it, first] = logicalCounts.try_emplace(mi);
                    if (first) it->second = countCanonicalLogicalVertices(cm);
                    out.vertices += it->second;
                    if (!measure) return;
                    if (surfaces && cm.indices.size() >= 3u) {
                        out.appendSurface(guid(owner), cm.positions.data(), static_cast<u32>(cm.positions.size()),
                                          cm.indices.data(), static_cast<u32>(cm.indices.size()), w, 1000.0,
                                          hasDir ? &axisDir : nullptr);
                    } else if (hasDir) {
                        for (Vec3f p : cm.positions)
                            out.include(dot(w.transformPoint({p.x, p.y, p.z}) * 1000.0, axisDir));
                    }
                };
                for (size_t i = 0; i < roots.size(); ++i) {
                    const EntityId rootId = roots[i];
                    const bool foundOcc = (rows[scene.toDense(rootId)].flags & PartRow::Visible) != 0;
                    const auto& list = groups[i];
                    if (!preflight && hasDir && !surfaces && list.size() > 1 && list.size() <= kInvalidU32) {
                        copies.resize(list.size());
                        std::unordered_map<u32, u32> last;
                        const auto& projection = qPlan.projectionMat;
                        for (u32 j = 0; j < list.size(); ++j) {
                            const auto m = Mat4d::mulAffine(projection, list[j]->world);
                            auto& prev = last.try_emplace(list[j]->meshIndex, kInvalidU32).first->second;
                            copies[j] = {{m.m[0], m.m[4], m.m[8]}, m.m[12], std::exchange(prev, j)};
                        }
                        if (!clearance::selectProjectionCopies(copies)) copies.clear();
                    } else copies.clear();
                    for (size_t j = 0; j < list.size(); ++j) {
                        const auto& occ = *list[j];
                        appendMesh(occ.ownerId, occ.sourceId, occ.meshIndex, occ.world, copies.empty() || copies[j].keep);
                    }
                    // A consumed source below a Symmetry has no published owner
                    // occurrence. Its mesh and its ordinary children still form a part.
                    scene.visitSubtree(rootId, [&](EntityId nid, u32 sl) {
                        if (rows[sl].roots[side] != kInvalidU32 && rows[sl].roots[side] != i) return false;
                        const auto k = scene.kinds()[sl];
                        const auto mi = scene.meshIndices()[sl];
                        const auto& world = scene.worldTransforms()[sl];
                        if (const auto* sd = scene.splineData(nid); !preflight && sd && !sd->cage.vertices.empty() &&
                            (!meshes || mi >= meshes->size() || (*meshes)[mi].positions.empty())) {
                            // Controls bound a curve but do not form a triangle surface.
                            out.conservative = true;
                            if (hasDir) {
                                SplineCageData::Bounds display;
                                sd->cage.controlBounds(&display);
                                const Mat4d worldMm = Mat4d::unpackAffine(scene.worldFrames()[sl].packedMm().data());
                                clearance::projectControlBox(axisDir, worldMm, display.min * 1000.0, display.max * 1000.0, out);
                            }
                        }
                        if (foundOcc) return true;
                        if ((k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) &&
                            (scene.flags()[sl] & kEntityEnabled)) {
                            std::vector<EvaluatedOccurrence> occurrences;
                            if (scene.collectGeneratorOccurrencesFor(nid, occurrences, false)) {
                                for (const auto& occ : occurrences)
                                    appendMesh(occ.ownerId.isValid() ? occ.ownerId : nid, occ.sourceId, occ.meshIndex, occ.world);
                            }
                            return false;
                        }
                        appendMesh(nid, nid, mi, scene.placedEntityWorld(nid, world));
                        return k != EntityKind::Boolean && k != EntityKind::Unite;
                    });
                }
                return out;
            };

            if (meshes && scene.hasReducedPatchMeshes()) {
                gatherSet(fromIds, 0u, true);
                gatherSet(toIds, 1u, true);
                if (!fullDetail.empty()) {
                    if (!scene.ensureFullPatchMeshes(*meshes, fullDetail))
                        return {false, "Cannot resolve full patch detail"};
                    allOccs.clear();
                    scene.collectEvaluatedOccurrences(allOccs, false);
                }
            }
            const auto a = gatherSet(fromIds, 0u), b = gatherSet(toIds, 1u);
            const auto identity = [&](reply::Record& row, bool first) {
                const auto& roots = first ? fromIds : toIds;
                auto ids = reply::array(roots.size());
                for (auto id : roots) reply::item(ids, guid(id));
                row.field("id", guid(roots.front()));
                row.field("ids", std::move(ids));
            };
            auto result = measureGap(qPlan, a, b, reply::Record(23), identity);
            if (result.missing != MissingPart::None) {
                const auto& ids = result.missing == MissingPart::From ? fromIds : toIds;
                return {false, "Part has no measurable geometry: " + guid(ids.front()), {}, "NO_GEOMETRY"};
            }
            return CommandResult::data(std::move(result.fields));
        });

    bus.registerCommand(Operation::BeltRoute,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const bool wasmHost = (!meshes && state->effects != nullptr);
            const ValueArgument rollersInput{args, "rollers"};
            if (!rollersInput) return {false, "Missing required array 'rollers'", {}, "INVALID_ARGUMENT"};
            const auto& rollersJ = rollersInput.value();
            if (rollersJ.kind != FrameValue::Kind::Array) {
                return {false, "'rollers' must be an array of roller objects", {}, "INVALID_ARGUMENT"};
            }

            if (wasmHost) {
                refreshTransforms(scene, *state);
            } else {
                JobSystem jobs(1);
                scene.evaluateHierarchy(jobs);
            }

            auto parseVec3 = [](const FrameValue* j, Vec3d& out) -> bool {
                return readFiniteVec3(j, out);
            };

            belt_routing::BeltRouteInput inp{};
            if (const auto* cl = CommandBus::getArg<bool>(args, "closed")) inp.closed = *cl;
            if (const auto* tw = CommandBus::getArg<f64>(args, "initialTwistDeg"); tw && std::isfinite(*tw)) inp.initialTwistDeg = *tw;
            if (const auto* aa = CommandBus::getArg<f64>(args, "approxAngleDeg"); aa && std::isfinite(*aa) && *aa > 0.0) inp.approxAngleDeg = *aa;

            if (const ValueArgument s{args, "startAttachment"}) {
                const auto& j = s.value();
                if (!parseVec3(&j, inp.startAttachment)) return {false, "startAttachment must be a 3-number vector (mm)", {}, "INVALID_ARGUMENT"};
                inp.hasStartAttachment = true;
            }
            if (const ValueArgument s{args, "endAttachment"}) {
                const auto& j = s.value();
                if (!parseVec3(&j, inp.endAttachment)) return {false, "endAttachment must be a 3-number vector (mm)", {}, "INVALID_ARGUMENT"};
                inp.hasEndAttachment = true;
            }
            if (const ValueArgument s{args, "section"}) {
                const auto& j = s.value();
                if (j.kind != FrameValue::Kind::Object) return {false, "section must be an object", {}, "INVALID_ARGUMENT"};
                if (const auto* w = j.findKey("width"); w && w->isNumber()) {
                    const f64 v = w->asNumber(std::numeric_limits<f64>::quiet_NaN());
                    if (std::isfinite(v)) inp.section.width = v;
                }
                if (const auto* b = j.findKey("backingOffset"); b && b->isNumber()) {
                    const f64 v = b->asNumber(std::numeric_limits<f64>::quiet_NaN());
                    if (std::isfinite(v)) inp.section.backingOffset = v;
                }
                if (const auto* t = j.findKey("tipOffset"); t && t->isNumber()) {
                    const f64 v = t->asNumber(std::numeric_limits<f64>::quiet_NaN());
                    if (std::isfinite(v)) inp.section.tipOffset = v;
                }
            }

            std::vector<size_t> queryRollerIndices;
            auto queryRollerIds = reply::array();
            inp.rollers.reserve(rollersJ.arrayVal.size());
            for (size_t i = 0; i < rollersJ.arrayVal.size(); ++i) {
                const FrameValue& rj = rollersJ.arrayVal[i];
                if (rj.kind != FrameValue::Kind::Object) return {false, "Each roller must be an object", {}, "INVALID_ARGUMENT"};
                belt_routing::BeltRollerInput rl{};
                EntityId ent = EntityId::invalid();
                if (const auto* idJ = rj.findKey("id"); idJ && idJ->kind == FrameValue::Kind::String && !idJ->strVal.empty()) {
                    rl.id = idJ->strVal;
                    ent = resolveArgumentOwner(scene, idJ->strVal);
                }
                const auto* prArg = rj.findKey("pitchRadius");
                const bool hasExplicitPitchRadius = prArg && prArg->isNumber() && std::isfinite(prArg->asNumber(std::numeric_limits<f64>::quiet_NaN()));
                if (ent.isValid() && scene.isAlive(ent)) {
                    const u32 sl = scene.toDense(ent);
                    const Mat4d& wm = scene.worldTransforms()[sl];
                    rl.id = scene.guids()[sl].toHex();
                    rl.center = wm.translationVec() * 1000.0;
                    const Vec3d rawAxis = wm.transformVector({0.0, 1.0, 0.0});
                    const f64 axisLen = std::hypot(rawAxis.x, rawAxis.y, rawAxis.z);
                    rl.axis = axisLen > 1e-12 ? (rawAxis * (1.0 / axisLen)) : Vec3d{0.0, 1.0, 0.0};
                    if (meshes && scene.meshIndices()[sl] < meshes->size()) {
                        const auto& cm = (*meshes)[scene.meshIndices()[sl]];
                        const Mat4d placedM = cm.placedFrame(wm);
                        rl.center = placedM.translationVec() * 1000.0;
                        if (!cm.positions.empty()) {
                            f64 maxR = 0.0;
                            for (const auto& p : cm.positions) {
                                const Vec3d dp = placedM.transformPoint({p.x, p.y, p.z}) * 1000.0 - rl.center;
                                const Vec3d rad = dp - rl.axis * dot(dp, rl.axis);
                                maxR = std::max(maxR, std::hypot(rad.x, rad.y, rad.z));
                            }
                            if (maxR > 0.0) rl.pitchRadius = maxR;
                        }
                    } else if (HostMeshMeta meta{}; !meshes && scene.resolveMeshMeta(scene.meshIndices()[sl], meta) &&
                               meta.localBounds.min.x <= meta.localBounds.max.x) {
                        const Mat4d placedM = scene.meshPlacedFrame(scene.meshIndices()[sl], wm);
                        if (!wasmHost) {
                            rl.center = placedM.translationVec() * 1000.0;
                            f64 maxR = 0.0;
                            for (int ix = 0; ix < 2; ++ix)
                                for (int iy = 0; iy < 2; ++iy)
                                    for (int iz = 0; iz < 2; ++iz) {
                                        const Vec3d lp{
                                            ix ? meta.localBounds.max.x : meta.localBounds.min.x,
                                            iy ? meta.localBounds.max.y : meta.localBounds.min.y,
                                            iz ? meta.localBounds.max.z : meta.localBounds.min.z};
                                        const Vec3d dp = placedM.transformPoint(lp) * 1000.0 - rl.center;
                                        const Vec3d rad = dp - rl.axis * dot(dp, rl.axis);
                                        maxR = std::max(maxR, std::hypot(rad.x, rad.y, rad.z));
                                    }
                            if (maxR > 0.0) rl.pitchRadius = maxR;
                        } else if (!hasExplicitPitchRadius) {
                            Vec3d bMin{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
                            Vec3d bMax{-std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()};
                            for (int ix = 0; ix < 2; ++ix)
                                for (int iy = 0; iy < 2; ++iy)
                                    for (int iz = 0; iz < 2; ++iz) {
                                        const Vec3d lp{
                                            ix ? meta.localBounds.max.x : meta.localBounds.min.x,
                                            iy ? meta.localBounds.max.y : meta.localBounds.min.y,
                                            iz ? meta.localBounds.max.z : meta.localBounds.min.z};
                                        const Vec3d wp = placedM.transformPoint(lp) * 1000.0;
                                        bMin.x = std::min(bMin.x, wp.x); bMin.y = std::min(bMin.y, wp.y); bMin.z = std::min(bMin.z, wp.z);
                                        bMax.x = std::max(bMax.x, wp.x); bMax.y = std::max(bMax.y, wp.y); bMax.z = std::max(bMax.z, wp.z);
                                    }
                            const f64 rEst = std::max((bMax.x - bMin.x) * 0.5, (bMax.z - bMin.z) * 0.5);
                            if (std::isfinite(rEst) && rEst > 0.0) rl.pitchRadius = rEst;
                        }
                    } else if (wasmHost && !hasExplicitPitchRadius) {
                        queryRollerIndices.push_back(i);
                        reply::item(queryRollerIds, rl.id);
                    }
                }
                if (const auto* cJ = rj.findKey("center")) {
                    if (!parseVec3(cJ, rl.center)) return {false, "roller.center must be a 3-number vector (mm)", {}, "INVALID_ARGUMENT"};
                } else if (!ent.isValid()) {
                    return {false, "Each roller requires either a valid scene 'id' or explicit 'center'", {}, "INVALID_ARGUMENT"};
                }
                if (const auto* aJ = rj.findKey("axis")) {
                    if (!parseVec3(aJ, rl.axis)) return {false, "roller.axis must be a 3-number vector", {}, "INVALID_ARGUMENT"};
                }
                if (hasExplicitPitchRadius) {
                    rl.pitchRadius = prArg->asNumber(rl.pitchRadius);
                }
                if (const auto* sd = rj.findKey("side"); sd && sd->kind == FrameValue::Kind::String) {
                    if (sd->strVal == "back") rl.side = belt_routing::BeltSide::Back;
                    else if (sd->strVal == "tooth") rl.side = belt_routing::BeltSide::Tooth;
                    else return {false, "roller.side must be 'tooth' or 'back'", {}, "INVALID_ARGUMENT"};
                }
                if (const auto* ws = rj.findKey("wrapSign"); ws && ws->isNumber()) {
                    const f64 v = ws->asNumber(std::numeric_limits<f64>::quiet_NaN());
                    if (std::isfinite(v)) rl.wrapSign = static_cast<i32>(std::llround(v));
                }
                if (const auto* tw = rj.findKey("twistAfterDeg"); tw && tw->isNumber()) {
                    const f64 v = tw->asNumber(std::numeric_limits<f64>::quiet_NaN());
                    if (std::isfinite(v)) rl.twistAfterDeg = v;
                } else if (const auto* tw2 = rj.findKey("twistDeg"); tw2 && tw2->isNumber()) {
                    const f64 v = tw2->asNumber(std::numeric_limits<f64>::quiet_NaN());
                    if (std::isfinite(v)) rl.twistAfterDeg = v;
                }
                inp.rollers.push_back(std::move(rl));
            }

            if (wasmHost && !queryRollerIndices.empty()) {
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    fx->queueRequest(querySlot, reply::record({
                        {"phase", "query"},
                        {"rollerIds", std::move(queryRollerIds)},
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) return finishHostReply(*queryRep);
                const auto* radiiVal = queryRep->data.isObject() ? queryRep->data.findKey("pitchRadii") : nullptr;
                if (!radiiVal || !radiiVal->isArray() || radiiVal->arrayVal.size() != queryRollerIndices.size()) {
                    return {false, "Invalid belt.route roller radius query reply", {}, "INVALID_ARGUMENT"};
                }
                for (size_t qi = 0u; qi < queryRollerIndices.size(); ++qi) {
                    const auto& el = radiiVal->arrayVal[qi];
                    if (el.isNumber()) {
                        const f64 rEst = el.asNumber(0.0);
                        if (std::isfinite(rEst) && rEst > 0.0) {
                            inp.rollers[queryRollerIndices[qi]].pitchRadius = rEst;
                        }
                    }
                }
            }

            auto res = belt_routing::solveBeltRoute(inp);
            if (!res.ok) return {false, res.error.empty() ? "Belt route solve failed" : res.error, {}, "INVALID_ARGUMENT"};

            std::string createdHash, createdName, createdType;
            if (const ValueArgument cs{args, "create"}) {
                const auto& cj = cs.value();
                if (cj.kind != FrameValue::Kind::Object) return {false, "create must be an object", {}, "INVALID_ARGUMENT"};
                std::string mode = "none";
                if (const auto* mJ = cj.findKey("mode"); mJ && mJ->kind == FrameValue::Kind::String) mode = mJ->strVal;
                if (mode != "none" && mode != "spline" && mode != "surface") {
                    return {false, "create.mode must be none, spline or surface", {}, "INVALID_ARGUMENT"};
                }
                if (mode != "none") {
                    EntityId parentId = EntityId::invalid();
                    if (const auto* pJ = cj.findKey("parent"); pJ && pJ->kind == FrameValue::Kind::String && !pJ->strVal.empty()) {
                        parentId = resolveArgumentOwner(scene, pJ->strVal);
                        if (!parentId.isValid()) return {false, "Unknown create.parent entity: " + pJ->strVal, {}, "NOT_FOUND"};
                    }
                    std::string objName = (mode == "spline") ? "Belt Pitch" : "Belt Surface";
                    if (const auto* nJ = cj.findKey("name"); nJ && nJ->kind == FrameValue::Kind::String && !nJ->strVal.empty()) objName = nJ->strVal;
                    std::string matTok;
                    if (const auto* matJ = cj.findKey("material"); matJ && matJ->kind == FrameValue::Kind::String && !matJ->strVal.empty()) {
                        matTok = matJ->strVal;
                    }

                    if (wasmHost) {
                        auto* fx = state->effects;
                        const u32 applySlot = fx->nextRequestSlot();
                        if (auto* applyRep = fx->replyFor(applySlot)) {
                            if (!applyRep->ok) return finishHostReply(*applyRep);
                            if (!applyRep->data.isObject()) {
                                return {false, "Invalid belt.route create reply", {}, "COMMAND_FAILED"};
                            }
                            createdHash = applyRep->data.getString("hash");
                            createdName = applyRep->data.getString("name", objName);
                            createdType = applyRep->data.getString("type", mode == "spline" ? "spline" : "spline_patch");
                        } else {
                            SplineCageData cage{};
                            const bool built = (mode == "spline")
                                ? belt_routing::buildBeltPitchSplineCage(res, inp.approxAngleDeg, cage)
                                : belt_routing::buildBeltSurfaceCage(res, inp.approxAngleDeg, cage);
                            if (!built) return {false, "Belt geometry is degenerate or exceeds expansion storage", {}, "INVALID_ARGUMENT"};
                            std::vector<u8> cageBlob;
                            std::string encErr;
                            if (!encodeSplineBlob(SplineShapeType::Spline, {}, &cage, 1.0, cageBlob, &encErr)) {
                                return {false, encErr.empty() ? "Failed to encode belt cage" : encErr, {}, "INVALID_ARGUMENT"};
                            }
                            auto applyParams = reply::record({
                                {"phase", "apply"},
                                {"mode", mode},
                                {"name", objName},
                            });
                            if (parentId.isValid()) {
                                reply::field(applyParams, "parent", scene.guids()[scene.toDense(parentId)].toHex());
                            }
                            if (!matTok.empty()) {
                                reply::field(applyParams, "material", matTok);
                            }
                            fx->queueRequest(applySlot, std::move(applyParams), std::move(cageBlob));
                            return CommandResult::suspendForHostEffects();
                        }
                    } else {
                        SplineCageData cage{};
                        const bool built = (mode == "spline")
                            ? belt_routing::buildBeltPitchSplineCage(res, inp.approxAngleDeg, cage)
                            : belt_routing::buildBeltSurfaceCage(res, inp.approxAngleDeg, cage);
                        if (!built) return {false, "Belt geometry is degenerate or exceeds expansion storage", {}, "INVALID_ARGUMENT"};
                        // Native SceneStore coordinates are metres (mm * 0.001)
                        rescaleSplineCage(cage, 0.001);

                        EntityCreateDesc desc{};
                        desc.name = objName;
                        desc.parent = parentId;
                        desc.kind = (mode == "spline") ? EntityKind::Spline : EntityKind::SplinePatch;
                        if (!matTok.empty()) {
                            u32 mIdx = kInvalidU32;
                            if (!resolveMaterialToken(scene, matTok, mIdx)) {
                                return {false, "Unknown create.material: " + matTok, {}, "NOT_FOUND"};
                            }
                            desc.materialId = mIdx;
                        }
                        JobSystem jobs(1);
                        const EntityId created = scene.createEntityWithUndo(desc, "Belt Route");
                        if (created.isValid()) {
                            SplineNodeData snd{};
                            snd.cage = std::move(cage);
                            snd.isSurfacePatch = (mode == "surface");
                            scene.setSplineData(created, std::move(snd), false);
                            if (mode == "surface") {
                                SplinePatchParams sp{};
                                sp.mode = SplinePatchMode::Cad;
                                sp.subdiv = 6u;
                                scene.setSplinePatchParams(created, sp, false);
                                if (meshes) {
                                    scene.publishCad(*meshes, &jobs);
                                }
                            }
                            scene.refreshLastCreateUndoSnapshot(created);
                            scene.evaluateHierarchy(jobs);
                            createdHash = scene.guids()[scene.toDense(created)].toHex();
                            createdName = objName;
                            createdType = (mode == "spline") ? "spline" : "spline_patch";
                        }
                    }
                }
            }

            using namespace reply;
            Value created;
            if (!createdHash.empty())
                created = record({{"hash", std::move(createdHash)}, {"name", std::move(createdName)}, {"type", std::move(createdType)}});
            auto result = CommandResult::fields({{"ok", true}, {"units", "mm"}, {"closed", res.closed},
                {"pitchLengthMm", res.pitchLengthMm}, {"totalWrapDeg", res.totalWrapDeg},
                {"totalArcMm", res.totalArcMm}, {"totalSpanMm", res.totalSpanMm},
                {"section", record({{"width", res.section.width}, {"backingOffset", res.section.backingOffset},
                    {"tipOffset", res.section.tipOffset}})}, {"rollers", array()}, {"spans", array()}, {"created", std::move(created)}});
            auto& data = *result.value;
            data.bind(data.root, "rollers", std::move(res.rollers), [](const auto& r, Value& row) {
                row = record({{"id", r.id}, {"center", xyz(r.center)}, {"axis", xyz(r.axis)},
                    {"pitchRadius", r.pitchRadius}, {"side", r.side == belt_routing::BeltSide::Back ? "back" : "tooth"},
                    {"wrapSign", r.wrapSign}, {"entryPoint", xyz(r.entryPoint)}, {"exitPoint", xyz(r.exitPoint)},
                    {"wrapAngleDeg", r.wrapAngleDeg}, {"arcLengthMm", r.arcLengthMm}});
            });
            data.bind(data.root, "spans", std::move(res.spans), [](const auto& s, Value& row) {
                row = record({{"fromId", s.fromId}, {"toId", s.toId}, {"startPoint", xyz(s.startPoint)},
                    {"endPoint", xyz(s.endPoint)}, {"direction", xyz(s.direction)}, {"lengthMm", s.lengthMm},
                    {"twistDeg", s.twistDeg}, {"crossed", s.crossed}});
            });
            return result;
        });

    bus.registerCommand(Operation::StockAudit,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            refreshTransforms(scene, *state);

            const f64 cutterAllow = CommandBus::getArg<f64>(args, "cutterAllowance")
                ? *CommandBus::getArg<f64>(args, "cutterAllowance") : 0.0;
            const f64 edgeAllow = CommandBus::getArg<f64>(args, "edgeAllowance")
                ? *CommandBus::getArg<f64>(args, "edgeAllowance") : 0.0;
            const bool checkEdge = CommandBus::getArg<bool>(args, "checkSheetEdge")
                ? *CommandBus::getArg<bool>(args, "checkSheetEdge") : false;
            if (!std::isfinite(cutterAllow) || cutterAllow < 0.0 ||
                !std::isfinite(edgeAllow) || edgeAllow < 0.0) {
                return {false, "cutterAllowance and edgeAllowance must be finite and nonnegative", {}, "INVALID_ARGUMENT"};
            }
            std::vector<u32> roots;
            bool discover = true;
            const auto addSheetCandidate = [&](EntityId root) { roots.push_back(scene.toDense(root)); };
            if (auto it = args.find("sheets"); it != args.end() && !std::holds_alternative<std::monostate>(it->second)) {
                discover = false;
                if (const auto* eid = std::get_if<EntityId>(&it->second)) {
                    if (!eid->isValid() || !scene.isAlive(*eid))
                        return {false, "Unknown stock sheet entity", {}, "NOT_FOUND"};
                    addSheetCandidate(*eid);
                } else if (const auto* list = std::get_if<std::vector<EntityId>>(&it->second)) {
                    for (EntityId e : *list) {
                        if (!e.isValid() || !scene.isAlive(e))
                            return {false, "Unknown stock sheet entity", {}, "NOT_FOUND"};
                        addSheetCandidate(e);
                    }
                } else if (const ValueArgument input{it->second}) {
                    const auto& j = input.value();
                    if (j.kind == FrameValue::Kind::Array) {
                        for (const auto& el : j.arrayVal) {
                            if (el.kind != FrameValue::Kind::String)
                                return {false, "sheets elements must be strings", {}, "INVALID_ARGUMENT"};
                            const EntityId e = resolveArgumentOwner(scene, el.strVal);
                            if (!e.isValid())
                                return {false, "Unknown stock sheet entity: " + el.strVal, {}, "NOT_FOUND"};
                            addSheetCandidate(e);
                        }
                    } else {
                        const auto* s = input.literal();
                        if (!s) return {false, "Invalid sheets", {}, "INVALID_ARGUMENT"};
                        const EntityId e = resolveArgumentOwner(scene, *s);
                        if (!e.isValid())
                            return {false, "Unknown stock sheet entity: " + *s, {}, "NOT_FOUND"};
                        addSheetCandidate(e);
                    }
                }
            }
            using S = StockRow;
            std::vector<BrowserNode> tree(scene.count());
            std::vector<S> stock(scene.count());
            for (u32 i = 0; i < scene.count(); ++i) {
                const auto id = scene.entityIds()[i];
                tree[i] = {scene.parentSlots()[i], scene.siblingOrderOf(id), 0};
                const auto* ref = scene.kinds()[i] == EntityKind::Instance ? scene.instanceParams(id) : nullptr;
                const EntityId srcId = ref && ref->sourceGuid.isValid() ? scene.findByGuid(ref->sourceGuid) : EntityId::invalid();
                const u32 source = (srcId.isValid() && scene.isAlive(srcId)) ? scene.toDense(srcId) : kInvalidU32;
                stock[i] = stockRow(scene.kinds()[i], (scene.flags()[i] & kEntityEnabled) != 0, source);
            }
            StockLayout layout;
            if (!layout.project(tree, stock, roots, discover))
                return {false, "Invalid stock hierarchy", {}, "INVALID_ARGUMENT"};

            const bool wasmHost = (!meshes && state->effects != nullptr);
            const FrameValue* hostCages = nullptr;
            const FrameValue* hostOccs = nullptr;
            if (wasmHost) {
                auto cageIds = reply::array();
                auto occurrenceIds = reply::array();
                for (const auto [slot, fields] : layout.reads()) {
                    if (fields & StockRead::Cage)
                        reply::item(cageIds, scene.guids()[slot].toHex());
                    if (fields & StockRead::Occurrences)
                        reply::item(occurrenceIds, scene.guids()[slot].toHex());
                }
                if (!cageIds.arrayVal.empty() || !occurrenceIds.arrayVal.empty()) {
                    auto* fx = state->effects;
                    const u32 rSlot = fx->nextRequestSlot();
                    auto* rep = fx->replyFor(rSlot);
                    if (!rep) {
                        fx->queueRequest(rSlot, reply::record({
                            {"phase", "query"},
                            {"cageIds", std::move(cageIds)},
                            {"occurrenceIds", std::move(occurrenceIds)}
                        }));
                        return CommandResult::suspendForHostEffects();
                    }
                    if (!rep->ok) return finishHostReply(*rep);
                    if (rep->data.kind != FrameValue::Kind::Object)
                        return {false, "Invalid stock audit query reply", {}, "INVALID_ARGUMENT"};
                    if (!cageIds.arrayVal.empty()) {
                        hostCages = rep->data.findKey("cages");
                        if (!hostCages || hostCages->kind != FrameValue::Kind::Array ||
                            hostCages->arrayVal.size() != cageIds.arrayVal.size())
                            return {false, "Invalid stock audit cages reply", {}, "INVALID_ARGUMENT"};
                    }
                    if (!occurrenceIds.arrayVal.empty()) {
                        hostOccs = rep->data.findKey("occurrences");
                        if (!hostOccs || hostOccs->kind != FrameValue::Kind::Array ||
                            hostOccs->arrayVal.size() != occurrenceIds.arrayVal.size())
                            return {false, "Invalid stock audit occurrences reply", {}, "INVALID_ARGUMENT"};
                    }
                }
            }

            std::vector<StockData> data(layout.reads().size());
            std::vector<u32> counts;
            std::deque<SplineCageData> generated;
            size_t index = 0;
            size_t cageIdx = 0;
            size_t occIdx = 0;
            for (const auto [slot, fields] : layout.reads()) {
                auto& item = data[index++];
                const auto owner = scene.entityIds()[slot];
                if (fields & StockRead::Identity) item.id = scene.guids()[slot].toHex();
                if (fields & StockRead::Placement) {
                    item.name = scene.names()[slot];
                    item.world = scene.worldFrames()[slot].millimetres();
                }
                if (fields & StockRead::Pivot) item.pivot = scene.pivotFrames()[slot].millimetres();
                if (fields & StockRead::Occurrences) {
                    if (wasmHost) {
                        const auto& el = hostOccs->arrayVal[occIdx++];
                        const f64 num = el.asNumber(-1.0);
                        if (!el.isNumber() || !std::isfinite(num) || std::trunc(num) != num ||
                            num < 0.0 || num > static_cast<f64>(std::numeric_limits<u32>::max()))
                            return {false, "Invalid stock occurrence count", {}, "INVALID_ARGUMENT"};
                        item.occurrences = static_cast<u32>(num);
                    } else {
                        if (counts.empty()) {
                            std::vector<EvaluatedOccurrence> occurrences;
                            scene.collectEvaluatedOccurrences(occurrences, false);
                            counts.resize(scene.count());
                            for (const auto& occ : occurrences)
                                if (const auto source = scene.toDense(occ.sourceId); source < counts.size()) ++counts[source];
                        }
                        item.occurrences = counts[slot];
                    }
                }
                if (fields & StockRead::Cage) {
                    if (wasmHost) {
                        const auto& el = hostCages->arrayVal[cageIdx++];
                        if (el.kind == FrameValue::Kind::Null || el.kind == FrameValue::Kind::Undefined) {
                            item.cage = nullptr;
                        } else if (el.kind == FrameValue::Kind::TypedBytes && el.typedVal.arrayKind == 0u) {
                            if (el.typedVal.bytes.empty()) {
                                item.cage = nullptr;
                            } else {
                                SplineAuthoringBlob blob{};
                                std::string decErr;
                                if (!decodeSplineBlob(el.typedVal.bytes, blob, &decErr)) {
                                    return {false, decErr.empty() ? "Invalid stock cage data" : decErr, {}, "INVALID_ARGUMENT"};
                                }
                                if (blob.data) {
                                    generated.push_back(std::move(*blob.data));
                                    item.cage = &generated.back();
                                } else if (parametric::isParamSplineType(blob.type)) {
                                    const auto ps = parametric::paramSplineFromSplineBlob(blob, 1.0);
                                    auto& cage = generated.emplace_back();
                                    parametric::generateParamSpline(ps, cage);
                                    item.cage = &cage;
                                } else {
                                    item.cage = nullptr;
                                }
                            }
                        } else {
                            return {false, "Invalid stock cage payload", {}, "INVALID_ARGUMENT"};
                        }
                    } else if (const auto* ps = scene.paramSplineDesc(owner)) {
                        auto& cage = generated.emplace_back();
                        parametric::generateParamSpline(*ps, cage);
                        item.cage = &cage;
                    } else if (const auto* sd = scene.splineData(owner)) {
                        item.cage = &sd->cage;
                    }
                }
            }
            return layout.audit(data, wasmHost ? 1.0 : 1000.0, cutterAllow, edgeAllow, checkEdge);
        });

    bus.registerCommand(Operation::DiagnosticsNormals,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId eid = *CommandBus::getArg<EntityId>(args, "id");
            if (!eid.isValid() || !scene.isAlive(eid)) return {false, "Entity not alive"};
            if (!meshes) {
                if (state->effects) {
                    bool hasRequestedCorners = false;
                    std::vector<u32> requestedCorners;
                    if (const ValueArgument cStr{args, "corners"}; cStr && !cStr.emptyText()) {
                        const auto& arr = cStr.value();
                        if (arr.kind != FrameValue::Kind::Array) {
                            return {false, "corners must be a JSON array of corner indices", {}, "INVALID_ARGUMENT"};
                        }
                        hasRequestedCorners = true;
                        requestedCorners.reserve(arr.arrayVal.size());
                        for (const auto& el : arr.arrayVal) {
                            u32 ci = 0u;
                            if (!exactNonNegU32(el, ci)) {
                                return {false, "Corner is outside mesh", {}, "INVALID_ARGUMENT"};
                            }
                            requestedCorners.push_back(ci);
                        }
                    }
                    auto* fx = state->effects;
                    const u32 slot = fx->nextRequestSlot();
                    auto* rep = fx->replyFor(slot);
                    if (!rep) {
                        auto req = reply::record({
                            {"phase", "query"},
                            {"id", scene.guids()[scene.toDense(eid)].toHex()},
                        });
                        if (hasRequestedCorners) {
                            auto cArr = reply::array(requestedCorners.size());
                            for (u32 c : requestedCorners) reply::item(cArr, c);
                            reply::field(req, "corners", std::move(cArr));
                        }
                        fx->queueRequest(slot, std::move(req));
                        return CommandResult::suspendForHostEffects();
                    }
                    if (!rep->ok) return finishHostReply(*rep);
                    if (!rep->data.isObject()) {
                        return {false, "Invalid diagnostics.normals query reply", {}, "INVALID_ARGUMENT"};
                    }
                    u32 totalNormals = 0u;
                    const auto* tnVal = rep->data.findKey("totalNormals");
                    if (!tnVal || !exactNonNegU32(*tnVal, totalNormals)) {
                        return {false, "Invalid mesh normals count", {}, "INVALID_ARGUMENT"};
                    }
                    std::span<const u32> meshIndicesSpan;
                    std::vector<u32> idxScratch;
                    if (!readTypedU32(rep->data.findKey("indices"), meshIndicesSpan, idxScratch)) {
                        return {false, "Invalid mesh indices buffer", {}, "INVALID_ARGUMENT"};
                    }
                    const auto* partsVal = rep->data.findKey("parts");
                    if (!partsVal || !partsVal->isArray()) {
                        return {false, "Invalid mesh normal parts", {}, "INVALID_ARGUMENT"};
                    }
                    std::vector<diag::NormalsOct16Part> octParts;
                    std::deque<std::vector<u32>> partScratch;
                    octParts.reserve(partsVal->arrayVal.size());
                    for (const auto& pv : partsVal->arrayVal) {
                        if (!pv.isObject()) {
                            return {false, "Invalid mesh normal part", {}, "INVALID_ARGUMENT"};
                        }
                        diag::NormalsOct16Part part{};
                        const auto* csV = pv.findKey("cornerStart");
                        const auto* ccV = pv.findKey("cornerCount");
                        const auto* ncV = pv.findKey("normalCount");
                        if (!csV || !ccV || !ncV ||
                            !exactNonNegU32(*csV, part.cornerStart) ||
                            !exactNonNegU32(*ccV, part.cornerCount) ||
                            !exactNonNegU32(*ncV, part.normalCount)) {
                            return {false, "Invalid mesh normal part header", {}, "INVALID_ARGUMENT"};
                        }
                        auto& riScratch = partScratch.emplace_back();
                        auto& nrScratch = partScratch.emplace_back();
                        if (!readTypedU32(pv.findKey("renderIndices"), part.renderIndices, riScratch) ||
                            !readTypedU32(pv.findKey("normalRecords"), part.normalRecords, nrScratch)) {
                            return {false, "Invalid mesh normal part buffers", {}, "INVALID_ARGUMENT"};
                        }
                        octParts.push_back(part);
                    }
                    diag::NormalsAuditReport audit{};
                    std::string nErr;
                    if (diag::evaluateNormalsOct16(totalNormals, meshIndicesSpan, octParts, requestedCorners, audit, nErr) != view::ViewStatus::Ok) {
                        return {false, nErr.empty() ? "Invalid mesh normals" : nErr, {}, "INVALID_ARGUMENT"};
                    }
                    auto result = CommandResult::fields({
                        {"records", audit.records},
                        {"corners", audit.corners},
                        {"invalidAliases", audit.invalidAliases},
                        {"logicalVertexMismatches", audit.logicalVertexMismatches},
                        {"samples", reply::array()},
                    }, eid);
                    result.value->bind(result.value->root, "samples", std::move(audit.samples),
                        [](const diag::NormalSample& s, reply::Value& row) {
                            row = reply::record({
                                {"corner", s.corner},
                                {"vertex", s.vertex},
                                {"normal", reply::numbers(s.normal[0], s.normal[1], s.normal[2])},
                            });
                        });
                    return result;
                }
                return {false, "Mesh diagnostics unavailable without GPU host", {}, "UNAVAILABLE"};
            }
            const u32 mi = inspectionMeshIndex(scene, meshes, eid);
            if (mi >= meshes->size()) return {false, "Object has no mesh", {}, "UNSUPPORTED"};
            const CanonicalMesh& cm = (*meshes)[mi];
            bool hasRequestedCorners = false;
            std::vector<u32> requestedCorners;
            if (const ValueArgument cStr{args, "corners"}; cStr && !cStr.emptyText()) {
                const auto& arr = cStr.value();
                if (arr.kind != FrameValue::Kind::Array) {
                    return {false, "corners must be a JSON array of corner indices", {}, "INVALID_ARGUMENT"};
                }
                hasRequestedCorners = true;
                requestedCorners.reserve(arr.arrayVal.size());
                for (const auto& el : arr.arrayVal) {
                    i64 ci = -1;
                    if (!exactIndex(el, ci) || ci < 0 || static_cast<size_t>(ci) >= cm.indices.size()) {
                        return {false, "Corner index out of range", {}, "INVALID_ARGUMENT"};
                    }
                    requestedCorners.push_back(static_cast<u32>(ci));
                }
            }
            diag::NormalsAuditReport rep{};
            std::string nErr;
            if (diag::evaluateNormalsF32(cm.normals, cm.indices, requestedCorners, hasRequestedCorners, rep, nErr) != view::ViewStatus::Ok) {
                return {false, nErr, {}, "INVALID_ARGUMENT"};
            }
            std::vector<std::array<f32, 3>> cornerSamples;
            cornerSamples.reserve(rep.samples.size());
            for (const auto& s : rep.samples) cornerSamples.push_back({s.normal[0], s.normal[1], s.normal[2]});
            const auto t = geometry::inspectTopology(cm.positions, cm.indices, cm.creaseAngleDeg, cm.patchHardEdges, false);
            using namespace reply;
            auto result = CommandResult::data(object(15), eid);
            auto& root = result.value->root;
            field(root, "meshes", 1);
            field(root, "vertices", cm.positions.size());
            field(root, "logicalVertices", cm.hasSourceRows() ? cm.sourceRows.count : t.uniqueVertices);
            field(root, "triangles", cm.indices.size() / 3);
            field(root, "records", rep.records);
            field(root, "corners", rep.corners);
            field(root, "invalidAliases", rep.invalidAliases);
            field(root, "logicalVertexMismatches", rep.logicalVertexMismatches);
            field(root, "hardEdges", t.hard);
            field(root, "softEdges", t.soft);
            field(root, "aliasMismatches", t.aliasMismatches);
            field(root, "invalidNormals", rep.invalidNormals);
            field(root, "cornerSamples", array());
            field(root, "samples", array());
            field(root, "ok", rep.invalidNormals == 0u);
            result.value->bind(root, "cornerSamples", std::move(cornerSamples), [](auto v, Value& row) {
                tuple(row, v[0], v[1], v[2]);
            });
            result.value->bind(root, "samples", std::move(rep.samples), [](const diag::NormalSample& s, Value& row) {
                row = record({{"corner", s.corner}, {"vertex", s.vertex},
                    {"normal", numbers(s.normal[0], s.normal[1], s.normal[2])}});
            });
            if (rep.invalidNormals) return {false, "Invalid mesh normals"};
            return result;
        });

    bus.registerCommand(Operation::DiagnosticsAppearance,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive", {}, "NOT_FOUND"};
            if (!meshes) {
                if (state->effects) {
                    std::vector<u32> reqCorners, reqFaces;
                    if (ValueArgument ca{args, "corners"}; ca) {
                        std::vector<i64> raw;
                        if (!integerList(ca.value(), raw)) return {false, "Invalid corners array", {}, "INVALID_ARGUMENT"};
                        reqCorners.reserve(raw.size());
                        for (i64 v : raw) {
                            if (v < 0 || v > static_cast<i64>(UINT32_MAX)) return {false, "Sample is outside mesh", {}, "INVALID_ARGUMENT"};
                            reqCorners.push_back(static_cast<u32>(v));
                        }
                    }
                    if (ValueArgument fa{args, "faces"}; fa) {
                        std::vector<i64> raw;
                        if (!integerList(fa.value(), raw)) return {false, "Invalid faces array", {}, "INVALID_ARGUMENT"};
                        reqFaces.reserve(raw.size());
                        for (i64 v : raw) {
                            if (v < 0 || v > static_cast<i64>(UINT32_MAX)) return {false, "Sample is outside mesh", {}, "INVALID_ARGUMENT"};
                            reqFaces.push_back(static_cast<u32>(v));
                        }
                    }
                    auto* fx = state->effects;
                    const u32 slot = fx->nextRequestSlot();
                    auto* rep = fx->replyFor(slot);
                    if (!rep) {
                        auto req = reply::record({
                            {"phase", "query"},
                            {"id", scene.guids()[scene.toDense(id)].toHex()},
                        });
                        if (!reqCorners.empty()) {
                            auto ca = reply::array(reqCorners.size());
                            for (u32 c : reqCorners) reply::item(ca, c);
                            reply::field(req, "corners", std::move(ca));
                        }
                        if (!reqFaces.empty()) {
                            auto fa = reply::array(reqFaces.size());
                            for (u32 f : reqFaces) reply::item(fa, f);
                            reply::field(req, "faces", std::move(fa));
                        }
                        fx->queueRequest(slot, std::move(req));
                        return CommandResult::suspendForHostEffects();
                    }
                    if (!rep->ok) return finishHostReply(*rep);
                    if (!rep->data.isObject()) {
                        return {false, "Invalid diagnostics.appearance query reply", {}, "INVALID_ARGUMENT"};
                    }
                    u32 cornerCount = 0u, triCount = 0u;
                    const auto* ccV = rep->data.findKey("cornerCount");
                    const auto* tcV = rep->data.findKey("triangleCount");
                    if (!ccV || !tcV || !exactNonNegU32(*ccV, cornerCount) || !exactNonNegU32(*tcV, triCount)) {
                        return {false, "Invalid mesh appearance counts", {}, "INVALID_ARGUMENT"};
                    }
                    std::span<const f32> uvSpan;
                    std::vector<f32> uvScratch;
                    if (const auto* uvV = rep->data.findKey("uv"); uvV &&
                        uvV->kind != FrameValue::Kind::Null && uvV->kind != FrameValue::Kind::Undefined) {
                        if (!readTypedF32(uvV, uvSpan, uvScratch)) {
                            return {false, "Invalid UV buffer payload", {}, "INVALID_ARGUMENT"};
                        }
                    }
                    const auto* tagsV = rep->data.findKey("tags");
                    if (!tagsV || !tagsV->isArray()) {
                        return {false, "Invalid material tags payload", {}, "INVALID_ARGUMENT"};
                    }
                    std::vector<material::AppearanceTagInput> tagInputs;
                    std::deque<std::vector<u32>> maskScratch;
                    tagInputs.reserve(tagsV->arrayVal.size());
                    for (const auto& tv : tagsV->arrayVal) {
                        if (!tv.isObject()) return {false, "Invalid material tag entry", {}, "INVALID_ARGUMENT"};
                        const auto* tUidV = tv.findKey("tagUid");
                        const auto* mUidV = tv.findKey("materialUid");
                        material::AppearanceTagInput ti{};
                        ti.tagUid = (tUidV && tUidV->isString()) ? std::string_view(tUidV->strVal) : std::string_view{};
                        ti.materialUid = (mUidV && mUidV->isString()) ? std::string_view(mUidV->strVal) : std::string_view{};
                        ti.hasMask = tv.getBool("hasMask", false);
                        if (ti.hasMask) {
                            auto& scratch = maskScratch.emplace_back();
                            if (!readTypedU32(tv.findKey("words"), ti.maskWords, scratch)) {
                                return {false, "Invalid material mask buffer", {}, "INVALID_ARGUMENT"};
                            }
                        }
                        tagInputs.push_back(ti);
                    }
                    material::AppearanceReport appRep;
                    std::string err;
                    const auto st = material::buildAppearanceReport(
                        cornerCount, triCount, uvSpan, reqCorners, reqFaces, tagInputs, appRep, err);
                    if (st != material::Status::Ok) {
                        return {false, err.empty() ? "Sample is outside mesh" : err, {}, material::statusErrorCode(st)};
                    }
                    return formatAppearanceReply(appRep, reqCorners, reqFaces, id);
                }
                return {false, "Object has no mesh", {}, "INVALID_ARGUMENT"};
            }
            if (!scene.ensureFullPatchMeshes(*meshes, id)) {
                return {false, "Cannot resolve full patch detail", {}, "NOT_READY"};
            }
            const u32 sl = scene.toDense(id);
            const u32 mi = scene.meshIndices()[sl];
            if (mi >= meshes->size() || (*meshes)[mi].indices.size() < 3u) {
                return {false, "Object has no mesh", {}, "INVALID_ARGUMENT"};
            }
            const CanonicalMesh& cm = (*meshes)[mi];
            const u32 cornerCount = static_cast<u32>(cm.indices.size());
            const u32 triCount = cornerCount / 3u;

            std::vector<u32> reqCorners, reqFaces;
            if (ValueArgument ca{args, "corners"}; ca) {
                std::vector<i64> raw;
                if (!integerList(ca.value(), raw)) return {false, "Invalid corners array", {}, "INVALID_ARGUMENT"};
                for (i64 v : raw) {
                    if (v < 0 || static_cast<u64>(v) >= cornerCount) return {false, "Sample is outside mesh", {}, "INVALID_ARGUMENT"};
                    reqCorners.push_back(static_cast<u32>(v));
                }
            }
            if (ValueArgument fa{args, "faces"}; fa) {
                std::vector<i64> raw;
                if (!integerList(fa.value(), raw)) return {false, "Invalid faces array", {}, "INVALID_ARGUMENT"};
                for (i64 v : raw) {
                    if (v < 0 || static_cast<u64>(v) >= triCount) return {false, "Sample is outside mesh", {}, "INVALID_ARGUMENT"};
                    reqFaces.push_back(static_cast<u32>(v));
                }
            }

            std::vector<f32> cornerUvs;
            if (cm.hasAuthoredUv && cm.uvs.size() == cm.positions.size()) {
                cornerUvs.resize(static_cast<size_t>(cornerCount) * 2u);
                for (u32 c = 0; c < cornerCount; ++c) {
                    const u32 vi = cm.indices[c];
                    const Vec2f uv = (vi < cm.uvs.size()) ? cm.uvs[vi] : Vec2f{0.0f, 0.0f};
                    cornerUvs[static_cast<size_t>(c) * 2u + 0u] = uv.x;
                    cornerUvs[static_cast<size_t>(c) * 2u + 1u] = uv.y;
                }
            }

            struct TagStorage {
                std::string      tagUid;
                std::string      matUid;
                bool             hasMask = false;
                std::vector<u32> words;
            };
            std::vector<TagStorage> tagStore;
            const auto* liveTags = scene.materialTags(id);
            const u32 wordCount = (triCount + 31u) / 32u;
            if (liveTags && !liveTags->empty()) {
                std::optional<PatchCellIndex> idx;
                std::vector<patch_mask::Range> ranges;
                tagStore.reserve(liveTags->size());
                for (const auto& t : *liveTags) {
                    auto& ts = tagStore.emplace_back();
                    ts.tagUid = t.tagUid.isValid() ? t.tagUid.toHex() : "";
                    const u32 matIdx = (t.materialId < scene.materials().size()) ? t.materialId : 0u;
                    ts.matUid = matIdx < scene.materials().size() ? scene.materials()[matIdx].uid.toHex() : "";
                    ts.hasMask = !SceneStore::isUnmaskedMaterialTag(t);
                    if (ts.hasMask) {
                        ts.words.assign(wordCount, 0u);
                        if (t.hasCells()) {
                            if (!cm.triCellIds.empty()) {
                                if (!idx) idx.emplace(scene.patchCellKeysForEntity(id));
                                if (ranges.empty()) ranges = patch_mask::ranges(cm.triCellIds, idx->keys.size());
                                std::vector<u32> resolved;
                                scene.resolveMaterialTagCells(id, t, resolved, nullptr, nullptr, nullptr, &*idx);
                                for (u32 ci : resolved) {
                                    if (ci >= ranges.size()) continue;
                                    const auto [first, cnt] = ranges[ci];
                                    for (u32 f = first; f < first + cnt && f < triCount; ++f) {
                                        ts.words[f >> 5u] |= (1u << (f & 31u));
                                    }
                                }
                            }
                        } else if (!t.maskTriangleCount || t.maskTriangleCount == triCount) {
                            for (u32 f : t.faceIndices) {
                                if (f < triCount) ts.words[f >> 5u] |= (1u << (f & 31u));
                            }
                        }
                    }
                }
            } else if (const u32 baseMid = scene.materialIds()[sl]; baseMid < scene.materials().size()) {
                auto& ts = tagStore.emplace_back();
                ts.tagUid = "";
                ts.matUid = scene.materials()[baseMid].uid.toHex();
                ts.hasMask = false;
            }

            std::vector<material::AppearanceTagInput> tagInputs;
            tagInputs.reserve(tagStore.size());
            for (const auto& ts : tagStore) {
                tagInputs.push_back({ts.tagUid, ts.matUid, ts.hasMask, ts.words});
            }

            material::AppearanceReport rep;
            std::string err;
            const auto st = material::buildAppearanceReport(cornerCount, triCount, cornerUvs, reqCorners, reqFaces, tagInputs, rep, err);
            if (st != material::Status::Ok) {
                return {false, err, {}, material::statusErrorCode(st)};
            }

            return formatAppearanceReply(rep, reqCorners, reqFaces, id);
        });

    bus.registerCommand(Operation::DiagnosticsFrame,
        [&scene, state, hostRender](const CommandArgs& args) -> CommandResult {
            const auto* nFramesP = CommandBus::getArg<i64>(args, "frames");
            const i64 nFrames = nFramesP ? *nFramesP : 3;
            if (nFrames < 1) return {false, "frames must be positive", {}, "INVALID_ARGUMENT"};
            // Both hosts return one FrameValue object per measured frame.
            constexpr size_t rowBytes = sizeof(hash::FrameValue) + 4 * sizeof(std::pair<std::string, hash::FrameValue>);
            if (static_cast<u64>(nFrames) > ExpansionBudget::remainingBytes() / rowBytes)
                return {false, "Insufficient memory for frame timing results", {}, "OUT_OF_MEMORY"};
            if (const auto* hr = hostRender(); hr && hr->measureFrames) {
                std::vector<HostFrameTiming> measured;
                HostWorklistStats wl{};
                u32 rw = 0u, rh = 0u;
                const auto count = static_cast<size_t>(nFrames);
                measured.reserve(count);
                if (!hr->measureFrames(count, measured, wl, rw, rh) || measured.size() != count) {
                    return {false, "Failed to measure frame timing"};
                }
                auto frames = reply::array(measured.size());
                for (const auto& t : measured) {
                    reply::item(frames, reply::record({{"id", t.id},
                        {"cpuMs", t.cpuMs}, {"gpuMs", t.gpuMs}, {"prepareMs", t.prepareMs}}));
                }
                auto base = sceneDiagnostics(scene);
                reply::field(base.value->root, "width", rw);
                reply::field(base.value->root, "height", rh);
                reply::field(base.value->root, "timestampQueries", true);
                reply::field(base.value->root, "worklist", reply::record({{"pages", wl.pages},
                    {"visMeshlets", wl.visMeshlets}, {"drawOverflow", wl.drawOverflow},
                    {"largeOverflow", wl.largeOverflow}, {"occludedOverflow", wl.occludedOverflow}}));
                reply::field(base.value->root, "frames", std::move(frames));
                return base;
            }
            if (state->effects) {
                return suspendForHostEffect(*state, reply::record({
                    {"frames", nFrames}
                }));
            }
            // Only a rendering host can publish measured frames.
            auto r = sceneDiagnostics(scene);
            reply::field(r.value->root, "frames", reply::array());
            return r;
        });

    bus.registerCommand(Operation::DiagnosticsImport,
        [&scene, state](const CommandArgs&) -> CommandResult {
            if (state->hasHostImportReport) {
                return CommandResult::data(state->hostImportReport ? *state->hostImportReport : FrameValue::makeNull());
            }
            u32 errs = 0;
            for (u32 i = 0; i < scene.count(); ++i) if (scene.entityError(scene.entityIds()[i])) ++errs;
            return CommandResult::fields({{"entities", scene.count()}, {"unknownHashRecords", scene.unknownHashRecords().size()},
                {"entityErrors", errs}});
        });

    bus.registerCommand(Operation::DiagnosticsMesh,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Mesh not available"};
            const u32 sl = scene.toDense(id);
            const auto* geometry = CommandBus::getArg<bool>(args, "geometry");
            const bool wantGeom = geometry && *geometry;
            if (!meshes && state->effects) {
                const Vec3d* volOrig = CommandBus::getArg<Vec3d>(args, "volumeOrigin");
                if (volOrig && (!std::isfinite(volOrig->x) || !std::isfinite(volOrig->y) || !std::isfinite(volOrig->z))) {
                    return {false, "volumeOrigin must be finite", {}, "INVALID_ARGUMENT"};
                }
                bool hasCells = false;
                std::vector<u32> reqCells;
                if (args.contains("cells")) {
                    const ValueArgument ca{args, "cells"};
                    std::vector<i64> raw;
                    if (!ca || !integerList(ca.value(), raw)) {
                        return {false, "Cells require valid general spline surface cell IDs", {}, "INVALID_ARGUMENT"};
                    }
                    hasCells = true;
                    reqCells.reserve(raw.size());
                    for (i64 v : raw) {
                        if (v < 0 || v > static_cast<i64>(UINT32_MAX)) {
                            return {false, "Cells require valid general spline surface cell IDs", {}, "INVALID_ARGUMENT"};
                        }
                        reqCells.push_back(static_cast<u32>(v));
                    }
                }
                const bool needReadback = wantGeom || !reqCells.empty();
                auto* fx = state->effects;
                const u32 slot = fx->nextRequestSlot();
                auto* rep = fx->replyFor(slot);
                if (!rep) {
                    auto req = reply::record({
                        {"phase", "query"},
                        {"id", scene.guids()[sl].toHex()},
                        {"geometry", wantGeom},
                    });
                    if (hasCells) {
                        auto cArr = reply::array(reqCells.size());
                        for (u32 c : reqCells) reply::item(cArr, c);
                        reply::field(req, "cells", std::move(cArr));
                    }
                    fx->queueRequest(slot, std::move(req));
                    return CommandResult::suspendForHostEffects();
                }
                if (!rep->ok) return finishHostReply(*rep);
                if (!rep->data.isObject()) {
                    return {false, "Invalid diagnostics.mesh query reply", {}, "INVALID_ARGUMENT"};
                }
                u32 vc = 0u, tc = 0u;
                const auto* vcV = rep->data.findKey("vertices");
                const auto* tcV = rep->data.findKey("triangles");
                Vec3d bMin{}, bMax{};
                if (!vcV || !tcV || !exactNonNegU32(*vcV, vc) || !exactNonNegU32(*tcV, tc) ||
                    !readFiniteVec3(rep->data.findKey("boundsMin"), bMin) ||
                    !readFiniteVec3(rep->data.findKey("boundsMax"), bMax)) {
                    return {false, "Invalid diagnostics.mesh summary payload", {}, "INVALID_ARGUMENT"};
                }
                const std::string storage = rep->data.getString("storage", "buffer");
                const bool generated = rep->data.getBool("generated", false);
                const bool visible = rep->data.getBool("visible", true);

                auto result = CommandResult::fields({
                    {"id", scene.guids()[sl].toHex()},
                    {"vertices", vc},
                    {"vertexCount", vc},
                    {"triangles", tc},
                    {"triangleCount", tc},
                    {"storage", storage},
                    {"generated", generated},
                    {"visible", visible},
                    {"bounds", reply::record({{"min", reply::xyz(bMin)}, {"max", reply::xyz(bMax)}})},
                }, id);

                if (needReadback) {
                    std::span<const f32> posSpan;
                    std::span<const u32> idxSpan;
                    std::vector<f32> posScratch;
                    std::vector<u32> idxScratch;
                    if (!readTypedF32(rep->data.findKey("positions"), posSpan, posScratch) ||
                        !readTypedU32(rep->data.findKey("indices"), idxSpan, idxScratch)) {
                        return {false, "Invalid diagnostics.mesh geometry buffers", {}, "INVALID_ARGUMENT"};
                    }
                    Vec3d localOriginMm{0.0, 0.0, 0.0};
                    if (const auto* loV = rep->data.findKey("localOrigin"); loV &&
                        loV->kind != FrameValue::Kind::Null && loV->kind != FrameValue::Kind::Undefined) {
                        if (!readFiniteVec3(loV, localOriginMm)) {
                            return {false, "Invalid localOrigin in diagnostics.mesh reply", {}, "INVALID_ARGUMENT"};
                        }
                    }
                    std::vector<diag::MeshDiagCellRange> cellRanges;
                    if (!reqCells.empty()) {
                        const auto* crV = rep->data.findKey("cellRanges");
                        if (!crV || !crV->isArray() || crV->arrayVal.size() != reqCells.size()) {
                            return {false, "Cells require valid general spline surface cell IDs", {}, "INVALID_ARGUMENT"};
                        }
                        cellRanges.reserve(crV->arrayVal.size());
                        for (const auto& item : crV->arrayVal) {
                            if (!item.isObject()) {
                                return {false, "Invalid cell range entry", {}, "INVALID_ARGUMENT"};
                            }
                            diag::MeshDiagCellRange cr{};
                            const auto* cidV = item.findKey("id");
                            const auto* stV = item.findKey("start");
                            const auto* cntV = item.findKey("count");
                            if (!cidV || !stV || !cntV ||
                                !exactNonNegU32(*cidV, cr.id) ||
                                !exactNonNegU32(*stV, cr.startVertex) ||
                                !exactNonNegU32(*cntV, cr.vertexCount)) {
                                return {false, "Invalid cell range entry", {}, "INVALID_ARGUMENT"};
                            }
                            cellRanges.push_back(cr);
                        }
                    }
                    diag::MeshDiagReport mrep{};
                    std::string merr;
                    const auto mst = diag::evaluateMeshDiagnostics(
                        posSpan, idxSpan, volOrig != nullptr, volOrig ? *volOrig : Vec3d{},
                        localOriginMm, cellRanges, mrep, merr);
                    if (mst != view::ViewStatus::Ok) {
                        return {false, merr.empty() ? "Invalid mesh geometry" : merr, {}, "INVALID_ARGUMENT"};
                    }
                    auto& root = result.value->root;
                    reply::field(root, "finite", mrep.finite);
                    reply::field(root, "indicesValid", mrep.indicesValid);
                    if (mrep.finite && mrep.indicesValid) {
                        reply::field(root, "signedVolume", mrep.signedVolume);
                    }
                    reply::field(root, "positionsSHA256", mrep.positionsSHA256);
                    reply::field(root, "indicesSHA256", mrep.indicesSHA256);
                    if (hasCells) {
                        auto cellsOut = reply::array(mrep.cells.size());
                        for (const auto& c : mrep.cells) {
                            reply::item(cellsOut, reply::record({
                                {"id", c.id},
                                {"vertices", c.vertices},
                                {"positionsSHA256", c.positionsSHA256},
                            }));
                        }
                        reply::field(root, "cells", std::move(cellsOut));
                    }
                }
                return result;
            }
            Mat4d placement;
            const u32 mi = inspectionMeshIndex(scene, meshes, id, &placement);
            if (mi == kInvalidU32) return {false, "Object has no mesh", {}, "UNSUPPORTED"};
            const auto summary = [&](u32 vc, u32 tc, const Aabb3f& local) {
                PointBounds bounds;
                bounds.addBox(placement, local);
                if (!vc || bounds.empty()) return CommandResult{false, "Object has no mesh", {}, "UNSUPPORTED"};
                return CommandResult::fields({{"id", scene.guids()[sl].toHex()},
                    {"vertices", vc}, {"vertexCount", vc}, {"triangles", tc}, {"triangleCount", tc},
                    {"bounds", reply::record({{"min", reply::xyz(bounds.min * 1000.0)},
                                               {"max", reply::xyz(bounds.max * 1000.0)}})}}, id);
            };
            if (!meshes) {
                HostMeshMeta meta{};
                if (!scene.resolveMeshMeta(mi, meta)) return {false, "Object has no mesh", {}, "UNSUPPORTED"};
                if (wantGeom || args.contains("cells")) return {false, "Mesh not available"};
                return summary(meta.vertexCount, meta.triCount, meta.localBounds);
            }
            const CanonicalMesh& cm = (*meshes)[mi];
            const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
            std::vector<f32> posMm;
            std::vector<u32> logIdx;
            bool allFinite = true;
            bool indicesValid = true;
            const u32 vc = wantGeom
                ? extractCanonicalLogicalMesh(cm, posMm, logIdx, allFinite, indicesValid)
                : countCanonicalLogicalVertices(cm);

            auto result = summary(vc, tc, cm.bounds);
            if (wantGeom && result.ok) {
                const Vec3d originMm = cm.localOrigin * 1000.0;
                const Vec3d* volOrig = CommandBus::getArg<Vec3d>(args, "volumeOrigin");
                diag::MeshDiagReport mrep{};
                std::string merr;
                const auto mst = diag::evaluateMeshDiagnostics(
                    posMm, logIdx, volOrig != nullptr, volOrig ? *volOrig : Vec3d{}, originMm, {}, mrep, merr);
                if (mst != view::ViewStatus::Ok) {
                    return {false, merr, {}, "INVALID_ARGUMENT"};
                }
                const bool effFinite = allFinite && mrep.finite;
                const bool effIdxOk  = indicesValid && mrep.indicesValid;
                auto& root = result.value->root;
                reply::field(root, "finite", effFinite);
                reply::field(root, "indicesValid", effIdxOk);
                reply::field(root, "signedVolume", (effFinite && effIdxOk) ? mrep.signedVolume : 0.0);
                reply::field(root, "positionsSHA256", mrep.positionsSHA256);
                reply::field(root, "indicesSHA256", mrep.indicesSHA256);
            }
            return result;
        });

    bus.registerCommand(Operation::DiagnosticsPixels,
        [state, hostRender, parsePixelPoints, buildPixelReply](const CommandArgs& args) -> CommandResult {
            std::vector<std::array<f64, 2>> pts;
            if (!parsePixelPoints(args, pts)) {
                return {false, "Expected pixel coordinates", {}, "INVALID_ARGUMENT"};
            }
            if (const auto* hr = hostRender(); hr && hr->readViewportPixels) {
                return buildPixelReply(hr->readViewportPixels(pts), false, false);
            }
            if (state->effects) {
                for (const auto& p : pts) {
                    if (!std::isfinite(p[0]) || !std::isfinite(p[1])) {
                        return {false, "Expected pixel coordinates", {}, "INVALID_ARGUMENT"};
                    }
                }
                const bool presentation = CommandBus::getArg<bool>(args, "presentation") &&
                    *CommandBus::getArg<bool>(args, "presentation");
                auto* fx = state->effects;
                const u32 slot = fx->nextRequestSlot();
                auto* rep = fx->replyFor(slot);
                if (!rep) {
                    auto ptsVal = reply::array(pts.size());
                    for (const auto& p : pts) reply::item(ptsVal, reply::numbers(p[0], p[1]));
                    fx->queueRequest(slot, reply::record({
                        {"phase", "query"},
                        {"points", std::move(ptsVal)},
                        {"presentation", presentation},
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!rep->ok) return finishHostReply(*rep);
                if (!rep->data.isObject()) {
                    return {false, "Invalid diagnostics.pixels reply", {}, "INVALID_ARGUMENT"};
                }
                HostPixelSampleResult sampleRes{};
                sampleRes.ok = true;
                sampleRes.width = state->activeViewW;
                sampleRes.height = state->activeViewH;
                if (const auto* wV = rep->data.findKey("width")) {
                    if (!exactNonNegU32(*wV, sampleRes.width)) {
                        return {false, "Invalid viewport width", {}, "INVALID_ARGUMENT"};
                    }
                }
                if (const auto* hV = rep->data.findKey("height")) {
                    if (!exactNonNegU32(*hV, sampleRes.height)) {
                        return {false, "Invalid viewport height", {}, "INVALID_ARGUMENT"};
                    }
                }
                if (!unpackPixelColors(rep->data, pts.size(), sampleRes.rgba)) {
                    return {false, "Invalid viewport pixel samples", {}, "INVALID_ARGUMENT"};
                }
                const bool hasXsYs =
                    unpackU32CoordList(rep->data.findKey("xs"), pts.size(), sampleRes.xs) &&
                    unpackU32CoordList(rep->data.findKey("ys"), pts.size(), sampleRes.ys);
                if (!hasXsYs) {
                    sampleRes.xs.resize(pts.size());
                    sampleRes.ys.resize(pts.size());
                    const auto* rectV = rep->data.findKey("rect");
                    if (rectV && rectV->isArray() && rectV->arrayVal.size() == 4u &&
                        sampleRes.width > 0u && sampleRes.height > 0u) {
                        const f64 rLeft = rectV->arrayVal[0].asNumber(std::numeric_limits<f64>::quiet_NaN());
                        const f64 rTop = rectV->arrayVal[1].asNumber(std::numeric_limits<f64>::quiet_NaN());
                        const f64 rW = rectV->arrayVal[2].asNumber(std::numeric_limits<f64>::quiet_NaN());
                        const f64 rH = rectV->arrayVal[3].asNumber(std::numeric_limits<f64>::quiet_NaN());
                        if (!std::isfinite(rLeft) || !std::isfinite(rTop) || !(rW > 0.0) || !(rH > 0.0)) {
                            return {false, "Invalid viewport rect", {}, "INVALID_ARGUMENT"};
                        }
                        PixelPlan plan{sampleRes.width, sampleRes.height};
                        for (size_t i = 0u; i < pts.size(); ++i) {
                            const f64 bx = (pts[i][0] - rLeft) * static_cast<f64>(sampleRes.width) / rW;
                            const f64 by = (pts[i][1] - rTop) * static_cast<f64>(sampleRes.height) / rH;
                            u32 px = 0u, py = 0u;
                            if (!plan.place(bx, by, false, px, py)) {
                                return {false, "Pixel is outside active view", {}, "INVALID_ARGUMENT"};
                            }
                            sampleRes.xs[i] = px;
                            sampleRes.ys[i] = py;
                        }
                    } else {
                        for (size_t i = 0u; i < pts.size(); ++i) {
                            const f64 cx = std::max(0.0, std::floor(pts[i][0]));
                            const f64 cy = std::max(0.0, std::floor(pts[i][1]));
                            sampleRes.xs[i] = sampleRes.width > 0u
                                ? std::min(static_cast<u32>(cx), sampleRes.width - 1u) : 0u;
                            sampleRes.ys[i] = sampleRes.height > 0u
                                ? std::min(static_cast<u32>(cy), sampleRes.height - 1u) : 0u;
                        }
                    }
                }
                return buildPixelReply(sampleRes, false, false);
            }
            return CommandResult::fields({{"available", false}, {"pixels", reply::array()}, {"nonBackgroundPixels", 0}});
        });

    bus.registerCommand(Operation::DiagnosticsReplicas,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const auto* requested = CommandBus::getArg<i64>(args, "limit");
            const i64 limit = requested ? *requested : INT64_MAX;
            const auto* start = CommandBus::getArg<i64>(args, "offset");
            const i64 offset = start ? *start : 0;
            if (offset < 0 || limit < 0) return {false, "Offset and limit must be non-negative", {}, "INVALID_ARGUMENT"};
            const u32 ownerSlot = scene.toDense(id);
            const auto owner = scene.guids()[ownerSlot].toHex();
            replica::ReplicaDiagReport rep;
            rep.offset = static_cast<u64>(offset);
            rep.requested = static_cast<u64>(limit);
            reply::Value distribution, resources;
            if (auto* host = state->effects) {
                const auto slot = host->nextRequestSlot();
                auto* read = host->replyFor(slot);
                if (!read) {
                    host->replicaReport = std::make_unique<replica::ReplicaDiagReport>(std::move(rep));
                    host->queueRequest(slot, reply::record({{"id", owner}}));
                    return CommandResult::suspendForHostEffects();
                }
                auto stream = std::move(host->replicaReport);
                if (!read->ok) return finishHostReply(*read);
                if (!stream || !stream->complete)
                    return {false, "Incomplete replica observation", {}, "COMMAND_FAILED"};
                rep = std::move(*stream);
                if (auto* dist = read->data.findKeyMut("distribution")) distribution = std::move(*dist);
                if (auto* gpu = read->data.findKeyMut("resources")) resources = std::move(*gpu);
            } else {
                std::vector<EvaluatedOccurrence> allOccs;
                const EntityKind gk = scene.kinds()[ownerSlot];
                const bool isFileInst = (gk == EntityKind::Instance) &&
                    scene.instanceParams(id) && !scene.instanceParams(id)->externalFile.empty() &&
                    !scene.instanceParams(id)->sourceGuid.isValid();
                std::string genErr;
                bool recoverable = false;
                if (gk == EntityKind::Instance || gk == EntityKind::Symmetry || gk == EntityKind::Cloner) {
                    if (!scene.collectGeneratorOccurrencesFor(id, allOccs, true, &genErr, &recoverable)) {
                        if (recoverable) {
                            for (const auto& prev : scene.lastEvaluatedOccurrences()) {
                                if (prev.ownerId == id || scene.isAncestorOf(id, prev.ownerId)) allOccs.push_back(prev);
                            }
                        }
                    }
                } else {
                    scene.collectEvaluatedOccurrences(allOccs, true);
                }
                const bool ownerVisible = scene.isSlotVisibleEffective(ownerSlot);
                Mat4d ownerWorldMm = scene.worldTransforms()[ownerSlot];
                for (int k = 12; k < 15; ++k) ownerWorldMm.m[k] *= 1000.0;
                Mat4d inv{};
                if (!Mat4d::tryInverseAffine(ownerWorldMm, inv))
                    return {false, "Singular replica owner frame"};
                for (const auto& o : allOccs) {
                    const bool inScope = (o.ownerId == id || scene.isAncestorOf(id, o.ownerId));
                    if (!inScope) continue;
                    const bool isDirect = (o.ownerId == id) && (o.sourceId != id || isFileInst);
                    const u32 srcSlot = scene.isAlive(o.sourceId) ? scene.toDense(o.sourceId) : ownerSlot;
                    u32 vCount = 0u, tCount = 0u;
                    bool isCurve = false;
                    if (meshes && o.meshIndex < meshes->size()) {
                        vCount = static_cast<u32>((*meshes)[o.meshIndex].positions.size());
                        tCount = static_cast<u32>((*meshes)[o.meshIndex].indices.size() / 3u);
                    } else if (HostMeshMeta meta{}; !meshes && scene.resolveMeshMeta(o.meshIndex, meta)) {
                        vCount = meta.vertexCount;
                        tCount = meta.triCount;
                    } else if (o.meshIndex == kInvalidU32) {
                        isCurve = true;
                    }
                    Mat4d worldMm = o.world;
                    for (int k = 12; k < 15; ++k) worldMm.m[k] *= 1000.0;
                    const u32 flags = ((ownerVisible && (o.flags & kEntityVisible)) ? replica::kOccVisible : 0u) |
                                      (isCurve ? replica::kOccCurve : 0u);
                    rep.append(isDirect, flags, scene.guids()[srcSlot], vCount, tCount, worldMm, inv, true);
                }
            }
            auto result = CommandResult::fields({
                {"id", owner},
                {"count", rep.count},
                {"visible", rep.visible},
                {"triangles", rep.triangles},
                {"occurrences", rep.occurrences},
                {"mirrored", rep.mirrored},
                {"hasActiveGenerators", scene.hasActiveGenerators()},
                {"distribution", std::move(distribution)},
                {"resources", std::move(resources)},
                {"copies", reply::array()}
            }, id);
            result.value->bind(result.value->root, "copies", std::move(rep.copies), [](const replica::DiagCopyRow& copy, auto& row) {
                row = reply::record({
                    {"source", copy.source.toHex()},
                    {"curve", copy.curve},
                    {"visible", copy.visible},
                    {"matrix", reply::matrix(Mat4d::unpackAffine(copy.matrixMm.data()), 4)},
                    {"worldMatrix", reply::matrix(Mat4d::unpackAffine(copy.worldMm.data()), 4)},
                    {"vertices", copy.vertexCount},
                    {"triangles", copy.triangleCount}
                });
            });
            return result;
        });

    bus.registerCommand(Operation::DiagnosticsSoftSelection,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const ValueArgument vStr{args, "vertices"};
            if (!vStr || vStr.emptyText()) return {false, "vertices array is required"};
            const auto& arr = vStr.value();
            if (arr.kind != FrameValue::Kind::Array) {
                return {false, "vertices must be a JSON array of vertex indices"};
            }
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            std::vector<f32> outWeights;
            u32 influenced = 0u;
            if (!meshes && state->effects) {
                HostMeshMeta meta{};
                if (!scene.resolveMeshMeta(mi, meta)) {
                    return {false, "Address mesh vertex IDs", {}, "INVALID_ARGUMENT"};
                }
                std::vector<u32> reqVerts;
                reqVerts.reserve(arr.arrayVal.size());
                for (const auto& el : arr.arrayVal) {
                    u32 vi = 0u;
                    if (!exactNonNegU32(el, vi) || vi >= meta.vertexCount) {
                        return {false, "Address mesh vertex IDs", {}, "INVALID_ARGUMENT"};
                    }
                    reqVerts.push_back(vi);
                }
                bool repEn = state->softSelEnabled;
                f64 repRadMm = state->softSelRadius;
                if (!repEn) {
                    outWeights.assign(reqVerts.size(), 0.0f);
                } else {
                    auto* fx = state->effects;
                    const u32 slot = fx->nextRequestSlot();
                    auto* rep = fx->replyFor(slot);
                    if (!rep) {
                        auto vArr = reply::array(reqVerts.size());
                        for (u32 vi : reqVerts) reply::item(vArr, vi);
                        fx->queueRequest(slot, reply::record({
                            {"phase", "query"},
                            {"id", scene.guids()[scene.toDense(id)].toHex()},
                            {"vertices", std::move(vArr)},
                        }));
                        return CommandResult::suspendForHostEffects();
                    }
                    if (!rep->ok) return finishHostReply(*rep);
                    if (!rep->data.isObject()) {
                        return {false, "Invalid diagnostics.softSelection reply", {}, "INVALID_ARGUMENT"};
                    }
                    repEn = rep->data.getBool("enabled", repEn);
                    if (const auto* infV = rep->data.findKey("influenced")) {
                        if (!exactNonNegU32(*infV, influenced)) {
                            return {false, "Invalid soft selection count", {}, "INVALID_ARGUMENT"};
                        }
                    }
                    if (const auto* rV = rep->data.findKey("radius"); rV && rV->isNumber()) {
                        const f64 rNum = rV->asNumber(repRadMm);
                        if (std::isfinite(rNum)) repRadMm = rNum;
                    }
                    const auto* wV = rep->data.findKey("weights");
                    if (wV && wV->kind == FrameValue::Kind::TypedBytes && wV->typedVal.arrayKind == 6u) {
                        if (wV->typedVal.bytes.size() != reqVerts.size() * sizeof(f32)) {
                            return {false, "Invalid soft selection weights buffer", {}, "INVALID_ARGUMENT"};
                        }
                        outWeights.resize(reqVerts.size());
                        if (!reqVerts.empty()) {
                            std::memcpy(outWeights.data(), wV->typedVal.bytes.data(), wV->typedVal.bytes.size());
                        }
                    } else if (wV && wV->isArray() && wV->arrayVal.size() == reqVerts.size()) {
                        outWeights.resize(reqVerts.size());
                        for (size_t i = 0u; i < reqVerts.size(); ++i) {
                            if (!wV->arrayVal[i].isNumber()) {
                                return {false, "Invalid soft selection weight", {}, "INVALID_ARGUMENT"};
                            }
                            outWeights[i] = static_cast<f32>(wV->arrayVal[i].asNumber(0.0));
                        }
                    } else {
                        return {false, "Invalid soft selection weights payload", {}, "INVALID_ARGUMENT"};
                    }
                }
                auto result = CommandResult::fields({{"id", scene.guids()[scene.toDense(id)].toHex()},
                    {"enabled", repEn}, {"influenced", influenced}, {"radius", repRadMm},
                    {"falloff", state->softSelFalloff}, {"weights", reply::array()}}, id);
                result.value->bind(result.value->root, "weights", std::move(outWeights),
                    [](f32 weight, auto& target) { reply::assign(target, weight); });
                return result;
            }
            if (!arr.arrayVal.empty()) {
                if (!meshes) {
                    HostMeshMeta meta{};
                    if (!scene.resolveMeshMeta(mi, meta)) return {false, "Entity has no polygon mesh"};
                    const u32 nVerts = meta.vertexCount;
                    std::vector<u32> reqVerts;
                    reqVerts.reserve(arr.arrayVal.size());
                    for (const auto& el : arr.arrayVal) {
                        i64 vi = -1;
                        if (!exactIndex(el, vi) || vi < 0 || static_cast<u32>(vi) >= nVerts) {
                            return {false, "Vertex index out of range"};
                        }
                        reqVerts.push_back(static_cast<u32>(vi));
                    }
                    if (!state->softSelEnabled) {
                        outWeights.assign(reqVerts.size(), 0.0f);
                    } else {
                        return {false, "Entity has no polygon mesh"};
                    }
                } else {
                    if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
                    const auto topo = mesh_edit::LogicalMeshTopology::build((*meshes)[mi]);
                    const u32 nVerts = topo.logicalVertexCount();
                    std::vector<u32> reqVerts;
                    reqVerts.reserve(arr.arrayVal.size());
                    for (const auto& el : arr.arrayVal) {
                        i64 vi = -1;
                        if (!exactIndex(el, vi) || vi < 0 || static_cast<u32>(vi) >= nVerts) {
                            return {false, "Vertex index out of range"};
                        }
                        reqVerts.push_back(static_cast<u32>(vi));
                    }
                    bool softEn = state->softSelEnabled;
                    f64 softRadMm = state->softSelRadius;
                    if (state->viewport.getSoftSelection) state->viewport.getSoftSelection(softEn, softRadMm);
                    if (!softEn) {
                        outWeights.assign(reqVerts.size(), 0.0f);
                    } else {
                        std::vector<u32> seeds;
                        if (getLiveSelectionMode(state) == "vertex" && scene.selectedEntity() == id) {
                            for (const auto& tok : state->selectedComponents) {
                                u32 vi = 0;
                                if (comp_sel::parseStrictU32(tok, vi) && vi < nVerts) seeds.push_back(vi);
                            }
                        }
                        JobSystem jobs(1);
                        scene.evaluateHierarchy(jobs);
                        const f64 radMeters = softRadMm * 0.001;
                        const Mat4d worldM = scene.worldTransforms()[scene.toDense(id)];
                        const std::vector<f32> allWeights = mesh_edit::computeSoftSelectionWeights(topo, seeds, radMeters, &worldM);
                        for (f32 w : allWeights) if (w > 0.0f) ++influenced;
                        outWeights.reserve(reqVerts.size());
                        for (u32 vi : reqVerts) outWeights.push_back(vi < allWeights.size() ? allWeights[vi] : 0.0f);
                    }
                }
            }
            bool repEn = state->softSelEnabled;
            f64 repRadMm = state->softSelRadius;
            if (state->viewport.getSoftSelection) state->viewport.getSoftSelection(repEn, repRadMm);
            auto result = CommandResult::fields({{"id", scene.guids()[scene.toDense(id)].toHex()},
                {"enabled", repEn}, {"influenced", influenced}, {"radius", repRadMm},
                {"falloff", state->softSelFalloff}, {"weights", reply::array()}}, id);
            result.value->bind(result.value->root, "weights", std::move(outWeights),
                [](f32 weight, auto& target) { reply::assign(target, weight); });
            return result;
        });

    registerCoreDocumentation(bus, scene, state);

    // =========================================================================
    // 12. Plugin Host (`plugins.list/describe/create/command` — exact Web schemas) & Local Collab
    // =========================================================================
    registerCorePluginsReadOnly(bus, state);

    bus.registerCommand(Operation::PluginsCreate,
        [&scene, state](const CommandArgs& args) -> CommandResult {
            const std::string& pid = *CommandBus::getArg<std::string>(args, "plugin");
            const auto* requested = CommandBus::getArg<std::string>(args, "type");
            if (state->effects) {
                if (!isValidPluginId(pid)) {
                    return {false, "Invalid plugin ID", {}, "INVALID_ARGUMENT"};
                }
                auto* fx = state->effects;
                const u32 slot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(slot)) {
                    if (!rep->ok) return finishHostReply(*rep);
                    EntityId createdId = EntityId::invalid();
                    if (rep->data.isObject()) {
                        const auto* hashV = rep->data.findKey("hash");
                        if (!hashV || !hashV->isString()) hashV = rep->data.findKey("id");
                        if (hashV && hashV->isString()) {
                            if (auto g = Guid128::fromHex(hashV->strVal)) createdId = scene.findByGuid(*g);
                        }
                    }
                    return finishHostReply(*rep, createdId);
                }
                auto req = reply::record({
                    {"phase", "apply"},
                    {"plugin", pid},
                });
                if (requested && !requested->empty()) {
                    reply::field(req, "type", *requested);
                }
                fx->queueRequest(slot, std::move(req));
                return CommandResult::suspendForHostEffects();
            }
            const PluginManifest* manifest = state->plugins->find(pid);
            if (!manifest) return {false, "Plugin not found: " + pid};
            if (!manifest->enabled) return {false, "Plugin is disabled: " + pid};
            const std::string type = requested ? *requested : manifest->objects.empty() ? "" : manifest->objects.front();
            if (type.empty() || std::find(manifest->objects.begin(), manifest->objects.end(), type) == manifest->objects.end()) {
                return {false, "Undeclared plugin object type: " + type};
            }
            const FrameValue* definitions = manifest->metadata.findKey("objects");
            const FrameValue* definition = nullptr;
            if (definitions && definitions->kind == FrameValue::Kind::Array) {
                for (const auto& candidate : definitions->arrayVal) {
                    const auto* candidateType = candidate.findKey("type");
                    if (candidateType && candidateType->kind == FrameValue::Kind::String && candidateType->strVal == type) {
                        definition = &candidate; break;
                    }
                }
            }
            if (!definition) return {false, "Canonical plugin object definition is unavailable"};
            hash::FrameValue parameters{}; parameters.kind = hash::FrameValue::Kind::Object;
            if (const auto* fields = definition->findKey("fields"); fields && fields->kind == FrameValue::Kind::Object) {
                for (const auto& [key, value] : fields->objectVal) {
                    const FrameValue* initial = &value;
                    if (value.kind == FrameValue::Kind::Array) {
                        if (value.arrayVal.empty()) return {false, "Plugin choices must not be empty"};
                        initial = &value.arrayVal.front();
                    }
                    parameters.objectVal.emplace_back(key, *initial);
                }
            }
            auto stringValue = [](const std::string& text) {
                hash::FrameValue value{}; value.kind = hash::FrameValue::Kind::String; value.strVal = text; return value;
            };
            hash::FrameValue plugin{}; plugin.kind = hash::FrameValue::Kind::Object;
            plugin.objectVal.emplace_back("id", stringValue(pid));
            plugin.objectVal.emplace_back("type", stringValue(type));
            plugin.objectVal.emplace_back("params", std::move(parameters));
            hash::FrameValue authoring{}; authoring.kind = hash::FrameValue::Kind::Object;
            authoring.objectVal.emplace_back("plugin", std::move(plugin));
            std::vector<u8> encoded;
            if (!hash::encodeFrameValue(authoring, encoded)) return {false, "Failed to encode plugin authoring"};
            auto previousSelection = scene.captureSelection();
            EntityCreateDesc desc{};
            const auto* name = definition->findKey("name");
            desc.name = name && name->kind == FrameValue::Kind::String ? name->strVal : type;
            desc.kind = EntityKind::Group;
            const EntityId id = scene.createEntity(desc);
            scene.setOpaqueObjectParams(id, encoded);
            scene.selectSingle(id);
            const EntitySnapshot snapshot = scene.snapshotEntity(id);
            history::SelectionEdit selOp{};
            selOp.modeFlags     = history::kSelApplyUndo | history::kSelApplyRedo;
            selOp.beforeOrdered = std::move(previousSelection.ordered);
            selOp.beforePrimary = previousSelection.primary;
            selOp.afterOrdered  = {snapshot.guid};
            selOp.afterPrimary  = snapshot.guid;
            HistoryEntry h{"Create Plugin Authoring", {}};
            h.ops.push_back(HistoryEntityCreateOp{snapshot});
            h.ops.push_back(std::move(selOp));
            scene.commitHistory(std::move(h));
            return CommandResult::fields({{"plugin", pid}, {"type", type}, {"id", snapshot.guid.toHex()},
                {"runtime", "unavailable"}, {"authoringOnly", true}}, id);
        });

    bus.registerCommand(Operation::PluginsCommand,
        [&bus, &scene, state](const CommandArgs& args) -> CommandResult {
            const std::string& token = *CommandBus::getArg<std::string>(args, "id");
            const std::string& operation = *CommandBus::getArg<std::string>(args, "operation");
            if (state->effects) {
                const EntityId targetId = resolveArgumentOwner(scene, token, true);
                if (!targetId.isValid() || !scene.isAlive(targetId)) {
                    return {false, "Object not found: " + token, {}, "NOT_FOUND"};
                }
                if (!isValidPluginOpId(operation)) {
                    return {false, "Unknown plugin operation: " + operation, {}, "UNKNOWN_TOOL"};
                }
                hash::FrameValue opArgs = hash::FrameValue::makeObject();
                if (auto it = args.find("args"); it != args.end() && !std::holds_alternative<std::monostate>(it->second)) {
                    if (const auto* da = std::get_if<DeclaredArguments>(&it->second)) {
                        if (da->raw) {
                            if (!da->raw->isObject()) return {false, "Plugin args must be an object", {}, "INVALID_ARGUMENT"};
                            opArgs = *da->raw;
                        }
                    } else if (const ValueArgument va{it->second}) {
                        if (!va.value().isObject()) return {false, "Plugin args must be an object", {}, "INVALID_ARGUMENT"};
                        opArgs = va.value();
                    } else {
                        return {false, "Plugin args must be an object", {}, "INVALID_ARGUMENT"};
                    }
                }
                auto* fx = state->effects;
                const u32 slot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(slot)) {
                    return finishHostReply(*rep, targetId);
                }
                fx->queueRequest(slot, reply::record({
                    {"phase", "apply"},
                    {"id", scene.guids()[scene.toDense(targetId)].toHex()},
                    {"operation", operation},
                    {"args", std::move(opArgs)},
                }));
                return CommandResult::suspendForHostEffects();
            }
            std::string pid = token;
            std::optional<hash::FrameValue> owner;
            if (const auto guid = Guid128::fromHex(token)) {
                const EntityId id = scene.findByGuid(*guid);
                if (!scene.isAlive(id) || !(owner = pluginAuthoring(scene, id))) return {false, "Plugin owner not found: " + token};
                pid = owner->findKey("id")->strVal;
            }
            const PluginManifest* manifest = state->plugins->find(pid);
            if (!manifest) return {false, "Plugin not found: " + pid};
            if (!manifest->enabled) return {false, "Plugin is disabled: " + pid};
            if (owner && std::find(manifest->objects.begin(), manifest->objects.end(), owner->findKey("type")->strVal) == manifest->objects.end()) {
                return {false, "Plugin owner type is not declared by this plugin"};
            }
            const auto declared = std::find_if(manifest->commands.begin(), manifest->commands.end(), [&](const PluginCommandDesc& command) {
                return command.name == operation;
            });
            if (declared == manifest->commands.end()) return {false, "Undeclared plugin operation: " + operation};
            std::string target = declared->targetCommand;
            if (target.empty()) target = pid + "." + operation;
            const bool available = bus.hasCommand(target);
            // Resolve the manifest before lending admission. Only this synchronous
            // call may reuse the plugin ticket. A reentrant public request stays busy.
            if (const auto* input = CommandBus::getArg<DeclaredArguments>(args, "args")) {
                if (available) return input->invoke(target);
                if (declared->nativeHostDiagnostic && !input->empty) return {false, "Invalid plugin status arguments"};
            } else {
                const auto* text = CommandBus::getArg<std::string>(args, "args");
                if (text && text->empty()) return {false, "Plugin args must be an object"};
                auto direct = callDeclaredPluginText(bus, scene, target, text ? std::string_view(*text) : std::string_view{}, !available);
                if (available || !direct.ok) return direct;
            }
            if (!declared->nativeHostDiagnostic)
                return {false, "Plugin command is unavailable: '" + pid + "." + operation + "' has no registered native handler"};
            auto status = CommandResult::fields({{"plugin", pid}, {"runtime", "unavailable"}, {"available", false},
                {"reason", "JavaScript plugin activation is not available in the native host"}});
            if (owner) {
                reply::field(status.value->root, "owner", token);
                reply::field(status.value->root, "type", owner->findKey("type")->strVal);
            }
            return status;
        });
}

} // namespace frame::editor::ai_detail
