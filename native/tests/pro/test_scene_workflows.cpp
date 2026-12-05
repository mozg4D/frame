// Standalone functional tests for SceneStore's portable C++23 implementation.
// Build/link/run commands and active contract mismatches are documented in
// work/pro-w1a-scene-workflows.md. No CMake registration or GPU is required.
// Assertions are always active, including when compiled with NDEBUG.

#include "core/job_system.hpp"
#include "core/math.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/primitives.hpp"
#include "io/hash_codec.hpp"
#include "io/mesh_io.hpp"
#include "scene/scene_store.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <source_location>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {
using namespace frame;

struct CaseAbort {};

class Checks {
public:
    std::string filter;
    bool listOnly = false;
    bool verboseFailures = false;

    bool expect(bool condition, std::string_view message,
                std::source_location where = std::source_location::current()) {
        ++assertions_;
        if (condition) return true;
        ++failures_;
        ++caseFailures_;
        if (verboseFailures || caseFailures_ <= 12) {
            std::cout << "  [FAIL] " << activeCase_ << " line " << where.line()
                      << ": " << message << '\n';
        }
        return false;
    }

    void require(bool condition, std::string_view message,
                 std::source_location where = std::source_location::current()) {
        if (!expect(condition, message, where)) throw CaseAbort{};
    }

    void run(std::string name, const std::function<void()>& test) {
        ++discovered_;
        if (!filter.empty() && name.find(filter) == std::string::npos) return;
        ++matched_;
        if (listOnly) {
            std::cout << name << '\n';
            return;
        }
        activeCase_ = std::move(name);
        caseFailures_ = 0;
        const auto firstAssertion = assertions_;
        const auto start = std::chrono::steady_clock::now();
        std::cout << "[RUN] " << activeCase_ << '\n';
        try {
            test();
        } catch (const CaseAbort&) {
            ++aborted_;
        } catch (const std::exception& error) {
            expect(false, std::string("unexpected exception: ") + error.what());
            ++aborted_;
        } catch (...) {
            expect(false, "unexpected non-standard exception");
            ++aborted_;
        }
        if (caseFailures_) ++failedCases_;
        if (!verboseFailures && caseFailures_ > 12) {
            std::cout << "  ... " << caseFailures_ - 12
                      << " additional failed assertions counted; use --verbose-failures\n";
        }
        const auto checks = assertions_ - firstAssertion;
        const auto elapsed = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - start).count();
        std::cout << "[CASE] " << activeCase_ << ": "
                  << (caseFailures_ ? "FAIL" : "PASS") << " ("
                  << checks - caseFailures_ << " passed, " << caseFailures_
                  << " failed, " << std::fixed << std::setprecision(3)
                  << elapsed << " s)\n";
    }

    int finish() const {
        if (matched_ == 0) {
            std::cerr << "No matching test cases (" << discovered_ << " available).\n";
            return 2;
        }
        if (listOnly) return 0;
        std::cout << "[WORKFLOW_SUMMARY] {\"cases\":" << matched_
                  << ",\"passed_cases\":" << matched_ - failedCases_
                  << ",\"failed_cases\":" << failedCases_
                  << ",\"assertions\":" << assertions_
                  << ",\"passed_assertions\":" << assertions_ - failures_
                  << ",\"failed_assertions\":" << failures_
                  << ",\"aborted_cases\":" << aborted_ << "}\n";
        return failures_ ? 1 : 0;
    }

private:
    std::string activeCase_;
    std::uint64_t discovered_ = 0, matched_ = 0, failedCases_ = 0;
    std::uint64_t assertions_ = 0, failures_ = 0, caseFailures_ = 0, aborted_ = 0;
};

bool sameMatrixBits(const Mat4d& a, const Mat4d& b) {
    for (std::size_t i = 0; i < 16; ++i) {
        if (std::bit_cast<std::uint64_t>(a.m[i]) !=
            std::bit_cast<std::uint64_t>(b.m[i])) return false;
    }
    return true;
}

bool nearMatrix(const Mat4d& a, const Mat4d& b, double tolerance = 1e-9) {
    for (std::size_t i = 0; i < 16; ++i) {
        if (!std::isfinite(a.m[i]) || !std::isfinite(b.m[i]) ||
            std::abs(a.m[i] - b.m[i]) > tolerance) return false;
    }
    return true;
}

std::string guidText(Guid128 guid) { return guid.toHex(); }

Guid128 guidOf(const SceneStore& scene, EntityId id) {
    return scene.isAlive(id) ? scene.guids().at(scene.toDense(id)) : Guid128{};
}

Mat4d worldOf(const SceneStore& scene, EntityId id) {
    return scene.worldTransforms().at(scene.toDense(id));
}

Mat4d localOf(const SceneStore& scene, EntityId id) {
    return scene.localTransforms().at(scene.toDense(id));
}

Mat4d pivotOf(const SceneStore& scene, EntityId id) {
    return scene.localPivots().at(scene.toDense(id));
}

// BEGIN HIERARCHY WORKFLOWS
// Hierarchy expectations use stable GUIDs, because Undo may recreate a handle.
// World matrices are checked at 1e-9; saved local matrices/pivots are checked
// bit-for-bit. No decomposition is used, so shear and reflections remain visible.
struct HierarchyRecord {
    Guid128 guid{}, parent{};
    Mat4d local{}, world{}, pivot{};
};

Mat4d hierarchyAffine(unsigned index) {
    const f64 n = static_cast<f64>(index + 1u);
    Mat4d shear = Mat4d::identity();
    shear.m[4] = 0.03125 * n;
    shear.m[8] = -0.015625 * n;
    shear.m[9] = 0.0234375;
    return Mat4d::mulAffine(Mat4d::trs(
        {1.125 * n, -0.8125 * n, 0.34375 * n},
        {0.017 * n, -0.029 * n, 0.013 * n},
        {(index % 3u == 1u ? -1.0 : 1.0) * (1.0 + n * 0.0125),
         0.875 + n * 0.00625, 1.125 - n * 0.003125}), shear);
}

EntityId hierarchyAdd(SceneStore& scene, EntityKind kind, EntityId parent,
                      const Mat4d& local, std::string name, u64 seed,
                      const Mat4d& pivot = Mat4d::identity()) {
    EntityCreateDesc desc;
    desc.guid = Guid128::fromSeed(seed);
    desc.name = std::move(name);
    desc.kind = kind;
    desc.parent = parent;
    desc.local = local;
    desc.pivot = pivot;
    // A mesh slot is sufficient for these hierarchy-only tests. Generator and
    // geometry evaluation use real CanonicalMesh fixtures in the next section.
    if (kind == EntityKind::Mesh) desc.meshIndex = 0;
    return scene.createEntity(desc);
}

std::vector<HierarchyRecord> hierarchyCapture(const SceneStore& scene) {
    std::vector<HierarchyRecord> result;
    result.reserve(scene.count());
    for (EntityId id : scene.entityIds()) {
        result.push_back({guidOf(scene, id), guidOf(scene, scene.parentOf(id)),
                          localOf(scene, id), worldOf(scene, id), pivotOf(scene, id)});
    }
    return result;
}

std::vector<Guid128> hierarchyChildren(const SceneStore& scene, EntityId parent) {
    std::vector<Guid128> result;
    for (EntityId id : scene.childrenOf(parent)) result.push_back(guidOf(scene, id));
    return result;
}

std::vector<Guid128> hierarchyPreorder(const SceneStore& scene) {
    std::vector<EntityId> roots;
    for (EntityId id : scene.entityIds()) {
        if (!scene.parentOf(id).isValid()) roots.push_back(id);
    }
    std::stable_sort(roots.begin(), roots.end(), [&](EntityId a, EntityId b) {
        return scene.siblingOrderOf(a) < scene.siblingOrderOf(b);
    });
    std::vector<Guid128> order;
    const auto visit = [&](const auto& self, EntityId id) -> void {
        order.push_back(guidOf(scene, id));
        for (EntityId child : scene.childrenOf(id)) self(self, child);
    };
    for (EntityId root : roots) visit(visit, root);
    return order;
}

std::string hierarchyOrderNames(const SceneStore& scene, const std::vector<Guid128>& order) {
    std::string result = "[";
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (i != 0) result += ", ";
        const EntityId id = scene.findByGuid(order[i]);
        result += id.isValid() ? scene.names().at(scene.toDense(id)) : guidText(order[i]);
    }
    return result + "]";
}

void hierarchyExpectWorlds(Checks& t, const SceneStore& scene,
                           const std::vector<HierarchyRecord>& expected,
                           const std::string& context) {
    for (const auto& record : expected) {
        const EntityId id = scene.findByGuid(record.guid);
        const std::string label = context + " / " + guidText(record.guid);
        if (!t.expect(id.isValid(), label + ": entity exists")) continue;
        t.expect(nearMatrix(worldOf(scene, id), record.world),
                 label + ": full Float64 world frame preserved within 1e-9");
    }
}

void hierarchyExpectExact(Checks& t, const SceneStore& scene,
                          const std::vector<HierarchyRecord>& expected,
                          const std::string& context) {
    t.expect(scene.count() == expected.size(), context + ": exact entity count");
    for (const auto& record : expected) {
        const EntityId id = scene.findByGuid(record.guid);
        const std::string label = context + " / " + guidText(record.guid);
        if (!t.expect(id.isValid(), label + ": stable entity identity restored")) continue;
        t.expect(guidOf(scene, scene.parentOf(id)) == record.parent,
                 label + ": exact parent restored");
        t.expect(sameMatrixBits(localOf(scene, id), record.local),
                 label + ": local matrix restored bit-for-bit");
        t.expect(sameMatrixBits(pivotOf(scene, id), record.pivot),
                 label + ": pivot restored bit-for-bit");
        t.expect(nearMatrix(worldOf(scene, id), record.world),
                 label + ": evaluated world frame restored within 1e-9");
    }
}

void runHierarchyWorkflows(Checks& t, JobSystem& jobs) {
    t.run("hierarchy/five-level-mixed-affine-reparent", [&] {
        SceneStore scene;
        const EntityId source = hierarchyAdd(scene, EntityKind::Mesh, {},
            hierarchyAffine(12), "Instance source", 0x1100);
        std::vector<EntityId> movable;
        EntityId parent{};
        for (unsigned level = 0; level < 5; ++level) {
            Mat4d local = hierarchyAffine(level);
            if (level == 0) {
                local.m[12] += 1024.125;
                local.m[13] -= 2048.375;
                local.m[14] += 512.625;
            }
            parent = hierarchyAdd(scene, EntityKind::Group, parent, local,
                "Nested Group " + std::to_string(level), 0x1110 + level,
                Mat4d::translation({0.125, -0.25, 0.375}));
            movable.push_back(parent);
        }
        const std::array<EntityKind, 5> kinds{
            EntityKind::ParamSolid, EntityKind::ParamSpline, EntityKind::Instance,
            EntityKind::Symmetry, EntityKind::Cloner};
        for (unsigned i = 0; i < kinds.size(); ++i) {
            parent = hierarchyAdd(scene, kinds[i], parent, hierarchyAffine(i + 5),
                "Mixed level " + std::to_string(i), 0x1120 + i,
                Mat4d::translation({-0.375, 0.625, 0.25}));
            if (kinds[i] == EntityKind::Instance) {
                scene.setInstanceParams(parent, InstanceParams{guidOf(scene, source), {}}, false);
            }
            movable.push_back(parent);
        }
        const EntityId leaf = hierarchyAdd(scene, EntityKind::Mesh, parent,
            hierarchyAffine(10), "Deep descendant", 0x1130);
        const EntityId alternate = hierarchyAdd(scene, EntityKind::Group, {},
            hierarchyAffine(13), "Alternate ancestor", 0x1140);
        const EntityId destination = hierarchyAdd(scene, EntityKind::Group, alternate,
            hierarchyAffine(14), "Alternate parent", 0x1141);
        scene.evaluateHierarchy(jobs);
        t.require(scene.depths().at(scene.toDense(leaf)) == 10,
                  "fixture contains five Groups plus all five requested generator kinds");
        scene.clearHistory();

        for (std::size_t index = 0; index < movable.size(); ++index) {
            const EntityId id = movable[index];
            const std::string label = "reparent node " + std::to_string(index);
            const auto before = hierarchyCapture(scene);
            const auto beforeOrder = hierarchyPreorder(scene);
            const EntityId oldParent = scene.parentOf(id);
            const Mat4d beforeLocal = localOf(scene, id);
            t.require(scene.reparentEntity(id, destination, true, true), label + ": accepted");
            scene.evaluateHierarchy(jobs);
            t.expect(scene.parentOf(id) == destination, label + ": new parent installed");
            t.expect(scene.undoDepth() == 1 && scene.redoDepth() == 0,
                     label + ": one chronological history entry");
            hierarchyExpectWorlds(t, scene, before, label);
            const auto after = hierarchyCapture(scene);
            const auto afterOrder = hierarchyPreorder(scene);
            t.require(scene.undo(), label + ": Undo succeeds");
            scene.evaluateHierarchy(jobs);
            t.expect(scene.parentOf(id) == oldParent &&
                         sameMatrixBits(localOf(scene, id), beforeLocal),
                     label + ": Undo restores exact original parent and local matrix");
            hierarchyExpectExact(t, scene, before, label + " Undo");
            t.expect(hierarchyPreorder(scene) == beforeOrder,
                     label + ": Undo restores hierarchy order");
            t.require(scene.redo(), label + ": Redo succeeds");
            scene.evaluateHierarchy(jobs);
            hierarchyExpectExact(t, scene, after, label + " Redo");
            t.expect(hierarchyPreorder(scene) == afterOrder,
                     label + ": Redo restores hierarchy order");
            t.require(scene.undo(), label + ": restore fixture");
            scene.evaluateHierarchy(jobs);
            scene.clearHistory();
        }
    });

    t.run("hierarchy/live-reparent-cycle-and-local-policy", [&] {
        SceneStore scene;
        const EntityId first = hierarchyAdd(scene, EntityKind::Group, {},
            hierarchyAffine(1), "First", 0x1201);
        const EntityId middle = hierarchyAdd(scene, EntityKind::Group, first,
            hierarchyAffine(2), "Middle", 0x1202);
        const EntityId child = hierarchyAdd(scene, EntityKind::ParamSolid, middle,
            hierarchyAffine(3), "Child", 0x1203);
        const EntityId target = hierarchyAdd(scene, EntityKind::Group, {},
            hierarchyAffine(4), "Target parent", 0x1204);
        scene.evaluateHierarchy(jobs);
        const Mat4d firstNew = hierarchyAffine(5);
        const Mat4d middleNew = hierarchyAffine(6);
        const Mat4d targetNew = hierarchyAffine(7);
        scene.setLocalTransform(first, firstNew);
        scene.setLocalTransform(middle, middleNew);
        scene.setLocalTransform(target, targetNew);
        const Mat4d childLocal = localOf(scene, child);
        const Mat4d liveExpected = Mat4d::mulAffine(
            Mat4d::mulAffine(firstNew, middleNew), childLocal);
        // Deliberately do not evaluateHierarchy before reparenting: neither
        // parent chain may be read from its stale cached world matrix.
        t.require(scene.reparentEntity(child, target, true, true),
                  "reparent uses current authored chains before hierarchy evaluation");
        scene.evaluateHierarchy(jobs);
        t.expect(nearMatrix(worldOf(scene, child), liveExpected),
                 "stale-cache reparent preserves the current authored world within 1e-9");
        t.require(scene.undo(), "Undo stale-cache reparent");
        scene.evaluateHierarchy(jobs);
        t.expect(scene.parentOf(child) == middle && sameMatrixBits(localOf(scene, child), childLocal),
                 "stale-cache Undo restores exact parent and local matrix");
        scene.clearHistory();

        const auto beforeRejected = hierarchyCapture(scene);
        const auto beforeOrder = hierarchyPreorder(scene);
        t.expect(!scene.reparentEntity(first, child, true, true), "ancestor cycle rejected");
        t.expect(!scene.reparentEntity(child, child, true, true), "self-parent rejected");
        t.expect(!scene.reparentEntity(child, middle, true, true), "same parent is a no-op");
        t.expect(!scene.reparentEntity(EntityId::invalid(), target, true, true),
                 "invalid entity rejected");
        t.expect(scene.undoDepth() == 0 && scene.redoDepth() == 0,
                 "rejected reparent operations create no history");
        hierarchyExpectExact(t, scene, beforeRejected, "rejected reparent");
        t.expect(hierarchyPreorder(scene) == beforeOrder, "rejected reparent leaves order untouched");

        t.require(scene.reparentEntity(child, target, false, true),
                  "explicit preserveWorldFrame=false is supported");
        scene.evaluateHierarchy(jobs);
        t.expect(sameMatrixBits(localOf(scene, child), childLocal),
                 "local-frame reparent preserves every authored local bit");
        t.expect(nearMatrix(worldOf(scene, child), Mat4d::mulAffine(targetNew, childLocal)),
                 "local-frame reparent uses new parent world");
        t.require(scene.undo(), "Undo local-frame reparent");
        scene.evaluateHierarchy(jobs);
        hierarchyExpectExact(t, scene, beforeRejected, "local-frame Undo");
    });

    for (bool differentParents : {false, true}) {
        t.run(std::string("hierarchy/group-") + (differentParents ? "mixed-parents" : "nested-selection"), [&] {
            SceneStore scene;
            const EntityId parent = hierarchyAdd(scene, EntityKind::Group, {},
                hierarchyAffine(1), "Parent", 0x1301);
            const EntityId otherParent = hierarchyAdd(scene, EntityKind::Group, {},
                hierarchyAffine(8), "Other parent", 0x1302);
            const EntityId a = hierarchyAdd(scene, EntityKind::ParamSolid, parent,
                hierarchyAffine(2), "A", 0x1310, Mat4d::translation({0.5, -0.25, 0.125}));
            hierarchyAdd(scene, EntityKind::Group, parent, hierarchyAffine(3), "B", 0x1311);
            const EntityId c = hierarchyAdd(scene, EntityKind::ParamSpline,
                differentParents ? otherParent : parent, hierarchyAffine(4), "C", 0x1312,
                Mat4d::translation({-0.5, 0.75, 0.5}));
            hierarchyAdd(scene, EntityKind::Group, parent, hierarchyAffine(5), "D", 0x1313);
            const EntityId descendant = hierarchyAdd(scene, EntityKind::Group, a,
                hierarchyAffine(6), "Selected descendant", 0x1314);
            const std::array<EntityId, 3> selection{a, descendant, c};
            scene.setSelection(selection);
            scene.evaluateHierarchy(jobs);
            scene.clearHistory();
            t.expect(scene.selectedRoots().size() == 2, "nested selection collapses to two selected roots");
            const auto before = hierarchyCapture(scene);
            const auto beforeOrder = hierarchyPreorder(scene);
            const auto siblingsBefore = hierarchyChildren(scene, parent);
            const Vec3d expectedCentre =
                (Mat4d::mulAffine(worldOf(scene, a), pivotOf(scene, a)).translationVec() +
                 Mat4d::mulAffine(worldOf(scene, c), pivotOf(scene, c)).translationVec()) * 0.5;
            const EntityId group = scene.groupSelected("Grouped parts", true);
            t.require(group.isValid(), "Group creates a parent");
            const Guid128 groupGuid = guidOf(scene, group);
            scene.evaluateHierarchy(jobs);
            t.expect(scene.parentOf(group) == parent, "Group inherits first selected root's parent");
            t.expect(nearMatrix(worldOf(scene, group), Mat4d::translation(expectedCentre)),
                     "Group origin is centroid of selected world pivots");
            t.expect(hierarchyChildren(scene, group) ==
                         std::vector<Guid128>{guidOf(scene, a), guidOf(scene, c)},
                     "Group retains authored selected-root order");
            std::vector<Guid128> expectedParentOrder;
            for (Guid128 sibling : siblingsBefore) {
                if (sibling == guidOf(scene, a)) expectedParentOrder.push_back(groupGuid);
                else if (sibling != guidOf(scene, c)) expectedParentOrder.push_back(sibling);
            }
            const auto actualParentOrder = hierarchyChildren(scene, parent);
            // AGENTS.md Objects Browser contract: Group wraps selected roots
            // at the first selected row and parent, retaining surrounding rows.
            t.expect(actualParentOrder == expectedParentOrder,
                     "Group occupies first selected row; expected " + hierarchyOrderNames(scene, expectedParentOrder) +
                     "; actual " + hierarchyOrderNames(scene, actualParentOrder));
            t.expect(scene.parentOf(descendant) == a, "nested selected descendant is not grouped twice");
            t.expect(scene.selectedCount() == 1 && scene.selectedEntity() == group,
                     "new Group becomes sole selection");
            t.expect(scene.undoDepth() == 1, "Group is one Undo entry");
            hierarchyExpectWorlds(t, scene, before, "Group");
            const auto grouped = hierarchyCapture(scene);
            const auto groupedOrder = hierarchyPreorder(scene);
            t.require(scene.undo(), "Undo Group");
            scene.evaluateHierarchy(jobs);
            t.expect(!scene.findByGuid(groupGuid).isValid(), "Undo removes newly created Group");
            hierarchyExpectExact(t, scene, before, "Group Undo");
            t.expect(hierarchyPreorder(scene) == beforeOrder, "Group Undo restores exact hierarchy order");
            t.require(scene.redo(), "Redo Group");
            scene.evaluateHierarchy(jobs);
            hierarchyExpectExact(t, scene, grouped, "Group Redo");
            t.expect(hierarchyPreorder(scene) == groupedOrder, "Group Redo restores exact hierarchy order");
        });
    }

    for (bool customOrder : {false, true}) {
        t.run(std::string("hierarchy/ungroup-") + (customOrder ? "custom-order" : "natural-order"), [&] {
            SceneStore scene;
            const EntityId parent = hierarchyAdd(scene, EntityKind::Group, {},
                hierarchyAffine(1), "Parent", 0x1400);
            const EntityId left = hierarchyAdd(scene, EntityKind::Group, parent,
                hierarchyAffine(2), "Left sibling", 0x1401);
            const EntityId group = hierarchyAdd(scene, EntityKind::Group, parent,
                hierarchyAffine(3), "Middle group", 0x1402);
            const EntityId a = hierarchyAdd(scene, EntityKind::ParamSolid, group,
                hierarchyAffine(4), "Child A", 0x1403);
            const EntityId b = hierarchyAdd(scene, EntityKind::ParamSpline, group,
                hierarchyAffine(5), "Child B", 0x1404);
            const EntityId c = hierarchyAdd(scene, EntityKind::Group, group,
                hierarchyAffine(6), "Child C", 0x1405);
            // This tail sibling is swap-moved when the middle Group is removed.
            const EntityId right = hierarchyAdd(scene, EntityKind::Group, parent,
                hierarchyAffine(7), "Right sibling", 0x1406);
            if (customOrder) {
                t.require(scene.reorderEntityRelativeTo(group, left, true, false),
                          "fixture explicitly orders middle Group");
                t.require(scene.reorderEntityRelativeTo(c, a, false, false),
                          "fixture explicitly orders children C,A,B");
            }
            scene.selectSingle(group);
            scene.evaluateHierarchy(jobs);
            scene.clearHistory();
            const Guid128 groupGuid = guidOf(scene, group);
            const auto before = hierarchyCapture(scene);
            const auto beforeOrder = hierarchyPreorder(scene);
            const auto childOrder = hierarchyChildren(scene, group);
            std::vector<Guid128> flattened{guidOf(scene, left)};
            flattened.insert(flattened.end(), childOrder.begin(), childOrder.end());
            flattened.push_back(guidOf(scene, right));

            t.require(scene.ungroupSelected(true) == 1, "Ungroup removes exactly one Group");
            scene.evaluateHierarchy(jobs);
            t.expect(!scene.findByGuid(groupGuid).isValid(), "Ungroup removes the Group identity");
            t.expect(scene.undoDepth() == 1, "Ungroup is one Undo entry");
            auto surviving = before;
            std::erase_if(surviving, [&](const auto& record) { return record.guid == groupGuid; });
            hierarchyExpectWorlds(t, scene, surviving, "Ungroup");
            for (EntityId child : {a, b, c}) {
                t.expect(scene.parentOf(child) == parent, "Ungroup lifts children to grandparent");
            }
            // Contract assertions remain active: children replace the Group at
            // its position, and Undo must restore the original ordered tree.
            const auto actualFlattened = hierarchyChildren(scene, parent);
            t.expect(actualFlattened == flattened,
                     "Ungroup replaces Group with its ordered children between unchanged siblings; expected " +
                     hierarchyOrderNames(scene, flattened) + "; actual " + hierarchyOrderNames(scene, actualFlattened));
            const auto ungrouped = hierarchyCapture(scene);
            const auto ungroupedOrder = hierarchyPreorder(scene);
            t.require(scene.undo(), "Undo Ungroup");
            scene.evaluateHierarchy(jobs);
            const EntityId restoredGroup = scene.findByGuid(groupGuid);
            t.require(restoredGroup.isValid(), "Undo restores stable Group identity");
            hierarchyExpectExact(t, scene, before, "Ungroup Undo");
            t.expect(hierarchyChildren(scene, restoredGroup) == childOrder,
                     "Ungroup Undo restores exact child order");
            const auto actualUndoOrder = hierarchyPreorder(scene);
            t.expect(actualUndoOrder == beforeOrder,
                     "Ungroup Undo restores exact hierarchy order including Group sibling position; expected " +
                     hierarchyOrderNames(scene, beforeOrder) + "; actual " + hierarchyOrderNames(scene, actualUndoOrder));
            t.require(scene.redo(), "Redo Ungroup");
            scene.evaluateHierarchy(jobs);
            hierarchyExpectExact(t, scene, ungrouped, "Ungroup Redo");
            t.expect(hierarchyPreorder(scene) == ungroupedOrder,
                     "Ungroup Redo restores exact hierarchy order from first execution");
        });
    }

    for (bool selected : {true, false}) {
        t.run(std::string("hierarchy/rescale-") + (selected ? "selected-pivots" : "empty-world-origin"), [&] {
            SceneStore scene;
            EntityId chain{};
            for (unsigned level = 0; level < 5; ++level) {
                chain = hierarchyAdd(scene, EntityKind::Group, chain,
                    hierarchyAffine(level), "Scale ancestor " + std::to_string(level),
                    0x1500 + level, Mat4d::translation({0.125, -0.375, 0.625}));
            }
            const EntityId child = hierarchyAdd(scene, EntityKind::ParamSolid, chain,
                hierarchyAffine(5), "Selected descendant", 0x1510);
            hierarchyAdd(scene, EntityKind::ParamSpline, child,
                hierarchyAffine(6), "Grandchild", 0x1511);
            const EntityId second = hierarchyAdd(scene, EntityKind::Group, {},
                hierarchyAffine(7), "Second selected root", 0x1512,
                Mat4d::translation({-0.875, 0.375, -0.625}));
            hierarchyAdd(scene, EntityKind::Group, {}, hierarchyAffine(8), "Unselected root", 0x1513);
            if (selected) {
                const std::array<EntityId, 3> ids{chain, child, second};
                scene.setSelection(ids);
                t.expect(scene.selectedRoots().size() == 2, "selected descendant is excluded from scaling roots");
            } else {
                scene.clearSelection();
            }
            scene.evaluateHierarchy(jobs);
            scene.clearHistory();
            const auto before = hierarchyCapture(scene);
            const auto selectionBefore = scene.selectedEntities();
            const u32 selectedCountBefore = scene.selectedCount();
            const EntityId primaryBefore = scene.selectedEntity();
            t.expect(selectedCountBefore == (selected ? 3u : 0u) && primaryBefore.isValid() == selected,
                     "rescale fixture has the requested cached count and primary-selection validity");
            const auto checkSelection = [&](std::string_view stage) {
                const std::string label(stage);
                t.expect(scene.selectedEntities() == selectionBefore,
                         label + ": selected entity set/order preserved");
                t.expect(scene.selectedCount() == selectedCountBefore,
                         label + ": cached selectedCount preserved, including zero");
                t.expect(scene.selectedEntity() == primaryBefore,
                         label + ": primary selectedEntity preserved, including invalid when empty");
            };
            const auto orderBefore = hierarchyPreorder(scene);
            const Mat4d childLocal = localOf(scene, child);
            const Vec3d pivotFirst = Mat4d::mulAffine(worldOf(scene, chain), pivotOf(scene, chain)).translationVec();
            const Vec3d pivotSecond = Mat4d::mulAffine(worldOf(scene, second), pivotOf(scene, second)).translationVec();
            const Mat4d scale = Mat4d::scale({10.0, 10.0, 10.0});
            const auto pivotDelta = [&](Vec3d point) {
                return Mat4d::mulAffine(Mat4d::translation(point),
                    Mat4d::mulAffine(scale, Mat4d::translation(-point)));
            };
            t.require(scene.rescaleSelectedOrScene(10.0, true), "rescale x10 succeeds");
            scene.evaluateHierarchy(jobs);
            t.expect(scene.undoDepth() == 1, "x10 is one Undo entry");
            for (const auto& record : before) {
                const EntityId id = scene.findByGuid(record.guid);
                Mat4d expectedWorld = record.world;
                if (!selected) expectedWorld = Mat4d::mulAffine(scale, record.world);
                else if (id == chain || scene.isAncestorOf(chain, id)) {
                    expectedWorld = Mat4d::mulAffine(pivotDelta(pivotFirst), record.world);
                } else if (id == second || scene.isAncestorOf(second, id)) {
                    expectedWorld = Mat4d::mulAffine(pivotDelta(pivotSecond), record.world);
                }
                t.expect(nearMatrix(worldOf(scene, id), expectedWorld),
                         "x10 scales exactly once about required origin: " + guidText(record.guid));
                t.expect(sameMatrixBits(pivotOf(scene, id), record.pivot),
                         "rescale preserves authored pivot matrix");
            }
            t.expect(sameMatrixBits(localOf(scene, child), childLocal),
                     "selected descendant local frame is not scaled a second time");
            checkSelection("x10");
            if (selected) {
                t.expect(length(Mat4d::mulAffine(worldOf(scene, chain), pivotOf(scene, chain)).translationVec() - pivotFirst) < 1e-9 &&
                         length(Mat4d::mulAffine(worldOf(scene, second), pivotOf(scene, second)).translationVec() - pivotSecond) < 1e-9,
                         "selected root world pivots remain fixed");
            }
            const auto timesTen = hierarchyCapture(scene);
            t.require(scene.rescaleSelectedOrScene(0.1, true), "rescale /10 succeeds");
            scene.evaluateHierarchy(jobs);
            hierarchyExpectWorlds(t, scene, before, "x10 then /10");
            t.expect(scene.undoDepth() == 2, "/10 creates exactly one further Undo entry");
            checkSelection("/10");
            const auto divided = hierarchyCapture(scene);

            t.require(scene.undo(), "Undo /10");
            scene.evaluateHierarchy(jobs);
            hierarchyExpectExact(t, scene, timesTen, "Undo /10");
            checkSelection("Undo /10");
            t.require(scene.undo(), "Undo x10");
            scene.evaluateHierarchy(jobs);
            hierarchyExpectExact(t, scene, before, "Undo x10");
            checkSelection("Undo x10");
            t.require(scene.redo(), "Redo x10");
            scene.evaluateHierarchy(jobs);
            hierarchyExpectExact(t, scene, timesTen, "Redo x10");
            checkSelection("Redo x10");
            t.require(scene.redo(), "Redo /10");
            scene.evaluateHierarchy(jobs);
            hierarchyExpectExact(t, scene, divided, "Redo /10");
            t.expect(hierarchyPreorder(scene) == orderBefore, "all rescale/history operations preserve hierarchy order");
            checkSelection("Redo /10");
            const u32 depthBeforeInvalid = scene.undoDepth();
            for (f64 invalid : {0.0, -10.0, 1e-10, std::numeric_limits<f64>::infinity(),
                                std::numeric_limits<f64>::quiet_NaN()}) {
                t.expect(!scene.rescaleSelectedOrScene(invalid, true),
                         "invalid/non-finite rescale factor rejected");
            }
            t.expect(scene.undoDepth() == depthBeforeInvalid, "invalid rescale creates no Undo entry");
            hierarchyExpectExact(t, scene, divided, "invalid rescale");
        });
    }

    t.run("hierarchy/isolate-preserves-visible-flags-and-history", [&] {
        SceneStore scene;
        const EntityId outer = hierarchyAdd(scene, EntityKind::Group, {},
            hierarchyAffine(1), "Outer", 0x1600);
        const EntityId chosen = hierarchyAdd(scene, EntityKind::Group, outer,
            hierarchyAffine(2), "Chosen subtree", 0x1601);
        const EntityId visible = hierarchyAdd(scene, EntityKind::Mesh, chosen,
            hierarchyAffine(3), "Visible child", 0x1602);
        const EntityId hidden = hierarchyAdd(scene, EntityKind::Mesh, chosen,
            hierarchyAffine(4), "Hidden child", 0x1603);
        const EntityId outside = hierarchyAdd(scene, EntityKind::Mesh, {},
            hierarchyAffine(5), "Outside subtree", 0x1604);
        scene.setVisible(hidden, false);
        scene.selectSingle(chosen);
        scene.evaluateHierarchy(jobs);
        t.require(scene.setNameWithUndo(outer, "Outer edit one"), "first history setup edit");
        t.require(scene.setNameWithUndo(outer, "Outer edit two"), "second history setup edit");
        t.require(scene.undo(), "history setup retains both Undo and Redo");
        const auto visibleFlags = scene.flags();
        const auto authored = hierarchyCapture(scene);
        const u32 undoDepth = scene.undoDepth(), redoDepth = scene.redoDepth();
        const u64 historyBytes = scene.historyBytes();
        const std::string undoLabel = scene.lastUndoLabel(), redoLabel = scene.lastRedoLabel();
        const auto unchanged = [&] {
            for (std::size_t i = 0; i < visibleFlags.size(); ++i) {
                t.expect((scene.flags().at(i) & kEntityVisible) == (visibleFlags[i] & kEntityVisible),
                         "Isolate leaves every authored kEntityVisible flag unchanged");
            }
            t.expect(scene.undoDepth() == undoDepth && scene.redoDepth() == redoDepth &&
                         scene.historyBytes() == historyBytes && scene.lastUndoLabel() == undoLabel &&
                         scene.lastRedoLabel() == redoLabel,
                     "Isolate leaves both history stacks, labels and byte accounting unchanged");
        };
        t.require(scene.toggleIsolateSelected(), "toggle enables Isolate for selected subtree");
        t.expect(scene.isIsolated() && scene.isEntityIsolated(chosen), "Isolate records explicit selected root");
        t.expect(scene.isSlotVisibleEffective(scene.toDense(chosen)) &&
                     scene.isSlotVisibleEffective(scene.toDense(visible)),
                 "Isolate includes chosen root and visible descendants");
        t.expect(!scene.isSlotVisibleEffective(scene.toDense(hidden)),
                 "Isolate does not reveal an authored-hidden descendant");
        t.expect(!scene.isSlotVisibleEffective(scene.toDense(outside)),
                 "Isolate excludes unrelated geometry");
        unchanged();
        t.expect(!scene.toggleIsolateSelected() && !scene.isIsolated(), "toggle disables Isolate");
        t.expect(scene.isSlotVisibleEffective(scene.toDense(outside)) &&
                     !scene.isSlotVisibleEffective(scene.toDense(hidden)),
                 "leaving Isolate restores effective visibility from authored flags");
        unchanged();

        const std::array<EntityId, 2> explicitIds{EntityId::invalid(), visible};
        t.require(scene.setIsolated(explicitIds), "explicit Isolate filters invalid IDs");
        t.expect(scene.isEntityIsolated(visible) && !scene.isEntityIsolated(chosen),
                 "explicit Isolate replaces its root set");
        t.expect(!scene.isSlotVisibleEffective(scene.toDense(outside)), "explicit Isolate hides outside geometry");
        unchanged();
        scene.clearIsolate();
        scene.clearIsolate();
        unchanged();
        scene.clearSelection();
        t.expect(!scene.toggleIsolateSelected() && !scene.isIsolated(),
                 "empty-selection Isolate is a no-op");
        t.expect(!scene.setIsolated(std::span<const EntityId>{}), "empty explicit Isolate stays disabled");
        unchanged();
        hierarchyExpectExact(t, scene, authored, "Isolate");
        t.require(scene.redo(), "pre-existing Redo remains executable after all Isolate operations");
        t.expect(scene.names().at(scene.toDense(outer)) == "Outer edit two",
                 "preserved Redo performs the original authored edit");
    });
}
// END HIERARCHY WORKFLOWS

// BEGIN GENERATOR WORKFLOWS
// Small, real canonical meshes are owned by the CPU host exactly as in the
// portable bridge. In particular, the clipboard tests must not secretly freeze
// geometry in this callback: cloning happens when SceneStore requests it.
void genInstallCloneCallback(SceneStore& scene, std::vector<CanonicalMesh>& meshes) {
    scene.setCloneMeshCallback([&meshes](u32 source) -> u32 {
        if (source >= meshes.size()) return kInvalidU32;
        CanonicalMesh copy = meshes[source];
        meshes.push_back(std::move(copy));
        return static_cast<u32>(meshes.size() - 1);
    });
}

EntityId genNode(SceneStore& scene, EntityKind kind, std::string name,
                 EntityId parent = EntityId::invalid(),
                 const Mat4d& local = Mat4d::identity()) {
    EntityCreateDesc desc{};
    desc.kind = kind;
    desc.name = std::move(name);
    desc.parent = parent;
    desc.local = local;
    return scene.createEntity(desc);
}

EntityId genMeshNode(SceneStore& scene, const std::vector<CanonicalMesh>& meshes,
                     u32 meshIndex, std::string name,
                     EntityId parent = EntityId::invalid(),
                     const Mat4d& local = Mat4d::identity()) {
    EntityCreateDesc desc{};
    desc.kind = EntityKind::Mesh;
    desc.name = std::move(name);
    desc.parent = parent;
    desc.local = local;
    desc.meshIndex = meshIndex;
    desc.localSphere = meshes.at(meshIndex).sphere;
    return scene.createEntity(desc);
}

u32 genMaterial(SceneStore& scene, std::string name, double hue) {
    MaterialRecord material{};
    material.name = std::move(name);
    material.h = hue;
    material.s = 61.25;
    material.l = 43.125;
    material.rough = 27.5;
    return scene.addMaterial(std::move(material));
}

bool genSamePositions(const CanonicalMesh& a, const CanonicalMesh& b) {
    if (a.positions.size() != b.positions.size()) return false;
    for (std::size_t i = 0; i < a.positions.size(); ++i) {
        const auto av = a.positions[i], bv = b.positions[i];
        if (std::bit_cast<u32>(av.x) != std::bit_cast<u32>(bv.x) ||
            std::bit_cast<u32>(av.y) != std::bit_cast<u32>(bv.y) ||
            std::bit_cast<u32>(av.z) != std::bit_cast<u32>(bv.z)) return false;
    }
    return a.indices == b.indices;
}

bool genSameUvs(const CanonicalMesh& a, const CanonicalMesh& b) {
    if (a.uvs.size() != b.uvs.size() || a.hasAuthoredUv != b.hasAuthoredUv) return false;
    for (std::size_t i = 0; i < a.uvs.size(); ++i) {
        if (std::bit_cast<u32>(a.uvs[i].x) != std::bit_cast<u32>(b.uvs[i].x) ||
            std::bit_cast<u32>(a.uvs[i].y) != std::bit_cast<u32>(b.uvs[i].y)) return false;
    }
    return sameMatrixBits(a.uvProjectionMatrix, b.uvProjectionMatrix);
}

std::vector<EvaluatedOccurrence> genOccurrences(const SceneStore& scene, EntityId generator) {
    std::vector<EvaluatedOccurrence> result;
    scene.collectGeneratorOccurrencesFor(generator, result);
    return result;
}

bool genSameOccurrences(const std::vector<EvaluatedOccurrence>& a,
                        const std::vector<EvaluatedOccurrence>& b,
                        std::size_t count = std::numeric_limits<std::size_t>::max()) {
    if (count == std::numeric_limits<std::size_t>::max()) {
        if (a.size() != b.size()) return false;
        count = a.size();
    }
    if (a.size() < count || b.size() < count) return false;
    for (std::size_t i = 0; i < count; ++i) {
        if (!sameMatrixBits(a[i].world, b[i].world) ||
            a[i].ownerId != b[i].ownerId || a[i].sourceId != b[i].sourceId ||
            a[i].meshIndex != b[i].meshIndex || a[i].materialId != b[i].materialId)
            return false;
    }
    return true;
}

void genCopyWorkflows(Checks& c, JobSystem& jobs) {
    c.run("generators/duplicate-independent-subtree-and-reference-remapping", [&] {
        SceneStore scene;
        std::vector<CanonicalMesh> meshes{primitives::makeCube(1.0f, 2.0f, 3.0f)};
        genInstallCloneCallback(scene, meshes);
        const EntityId parent = genNode(scene, EntityKind::Group, "Parent", {},
            Mat4d::trs({4.25, -2.0, 0.125}, {0.1, 0.2, -0.3}, {1.5, 0.75, 2.0}));
        const EntityId root = genNode(scene, EntityKind::Group, "Part", parent,
            Mat4d::translation({1.0, 2.0, -3.0}));
        const EntityId source = genMeshNode(scene, meshes, 0, "", root,
            Mat4d::translation({-0.125, 0.75, 1.5}));
        const EntityId instance = genNode(scene, EntityKind::Instance, "Linked part", root,
            Mat4d::translation({3.0, 0.0, 0.0}));
        scene.setInstanceParams(instance, InstanceParams{guidOf(scene, source), {}});
        scene.setLocalPivot(source, Mat4d::translation({0.25, -0.5, 0.125}));
        scene.evaluateHierarchy(jobs);
        const Mat4d originalRootWorld = worldOf(scene, root);
        const CanonicalMesh originalMesh = meshes[0];
        scene.selectSingle(root);
        const std::array<EntityId, 1> roots{root};
        const auto copies = scene.duplicateEntities(roots, true);
        c.require(copies.size() == 1, "duplicate returns exactly one selected root");
        const EntityId copyRoot = copies[0];
        const Guid128 copyGuid = guidOf(scene, copyRoot);
        c.expect(copyGuid != guidOf(scene, root), "duplicate root has a fresh GUID");
        c.expect(scene.parentOf(copyRoot) == parent, "duplicate retains original parent");
        c.expect(scene.undoDepth() == 1, "duplicate is one history entry");
        c.expect(scene.selectedRoots() == copies, "duplicate selects the copied root");
        const auto children = scene.childrenOf(copyRoot);
        c.require(children.size() == 2, "duplicate retains both mesh and Instance children");
        EntityId copySource{}, copyInstance{};
        for (const EntityId child : children) {
            if (scene.kinds()[scene.toDense(child)] == EntityKind::Mesh) copySource = child;
            if (scene.kinds()[scene.toDense(child)] == EntityKind::Instance) copyInstance = child;
        }
        c.require(scene.isAlive(copySource) && scene.isAlive(copyInstance), "copied child kinds are preserved");
        c.expect(scene.names()[scene.toDense(copySource)].empty(), "duplicate preserves an empty source name");
        c.expect(sameMatrixBits(localOf(scene, copySource), localOf(scene, source)), "duplicate retains exact child local matrix");
        c.expect(sameMatrixBits(pivotOf(scene, copySource), pivotOf(scene, source)), "duplicate retains exact child pivot");
        c.require(scene.instanceParams(copyInstance) != nullptr, "copied Instance parameters exist");
        c.expect(scene.instanceParams(copyInstance)->sourceGuid == guidOf(scene, copySource),
                 "copied internal Instance references the copied source");
        const u32 copyMesh = scene.meshIndices()[scene.toDense(copySource)];
        c.require(copyMesh < meshes.size(), "duplicate mesh index is valid");
        c.expect(copyMesh != 0, "host callback gives duplicate independent canonical geometry");
        c.expect(genSamePositions(meshes[copyMesh], originalMesh) && genSameUvs(meshes[copyMesh], originalMesh),
                 "duplicate preserves geometry bits and authored UVs");
        scene.evaluateHierarchy(jobs);
        c.expect(nearMatrix(worldOf(scene, copyRoot), originalRootWorld), "duplicate world placement is preserved");
        meshes[0].positions[0].x += 7.0f;
        c.expect(genSamePositions(meshes[copyMesh], originalMesh), "editing source vertices does not change duplicate");
        c.expect(scene.undo(), "duplicate Undo succeeds");
        c.expect(!scene.findByGuid(copyGuid).isValid(), "duplicate Undo removes the entire copied subtree");
        c.expect(scene.count() == 4, "duplicate Undo retains exactly the original hierarchy");
        c.expect(scene.redo(), "duplicate Redo succeeds");
        const EntityId restored = scene.findByGuid(copyGuid);
        c.require(scene.isAlive(restored), "duplicate Redo restores the same root GUID");
        scene.evaluateHierarchy(jobs);
        c.expect(nearMatrix(worldOf(scene, restored), originalRootWorld), "duplicate Redo restores world placement");
        c.expect(scene.subtreeOf(restored).size() == 3, "duplicate Redo restores both descendants");
        c.expect(genSamePositions(meshes[copyMesh], originalMesh), "duplicate Redo keeps its frozen mesh");
    });

    c.run("generators/clipboard-post-paste-mesh-and-material-independence", [&] {
        SceneStore scene;
        SceneClipboard clipboard;
        std::vector<CanonicalMesh> meshes{primitives::makeCube(1.0f, 2.0f, 3.0f)};
        genInstallCloneCallback(scene, meshes);
        const u32 material = genMaterial(scene, "Source appearance", 215.25);
        const EntityId parent = genNode(scene, EntityKind::Group, "Translated parent", {},
            Mat4d::trs({3.5, 8.25, -4.5}, {0.2, -0.3, 0.1}, {1.25, 2.0, 0.75}));
        const EntityId source = genMeshNode(scene, meshes, 0, "Clipboard part", parent,
            Mat4d::translation({0.5, -0.25, 3.0}));
        scene.setEntityMaterial(source, material);
        scene.setLocalPivot(source, Mat4d::translation({0.1, -0.2, 0.3}));
        scene.evaluateHierarchy(jobs);
        const Mat4d copiedWorld = worldOf(scene, source);
        const Mat4d copiedPivot = pivotOf(scene, source);
        const CanonicalMesh copiedMesh = meshes[0];
        const auto copiedMaterial = scene.materials()[material].toParamsArray();
        scene.selectSingle(source);
        c.require(clipboard.copySelected(scene), "Copy captures the selected mesh");
        c.expect(scene.undoDepth() == 0, "Copy does not push an Undo entry");
        const auto pasted = clipboard.paste(scene, true);
        c.require(pasted.size() == 1, "Paste returns one root");
        const EntityId pastedId = pasted[0];
        const Guid128 pastedGuid = guidOf(scene, pastedId);
        const u32 pastedMesh = scene.meshIndices()[scene.toDense(pastedId)];
        c.require(pastedMesh < meshes.size(), "pasted canonical mesh exists");
        scene.evaluateHierarchy(jobs);
        c.expect(!scene.parentOf(pastedId).isValid(), "pasted root is detached from the source parent");
        c.expect(nearMatrix(worldOf(scene, pastedId), copiedWorld), "Paste retains the source-time world frame");
        c.expect(sameMatrixBits(pivotOf(scene, pastedId), copiedPivot), "Paste retains exact local pivot");
        c.expect(genSamePositions(meshes[pastedMesh], copiedMesh) && genSameUvs(meshes[pastedMesh], copiedMesh),
                 "Paste initially retains geometry and authored UVs");
        meshes[0].positions[0].y += 9.0f;
        meshes[0].uvs[0].x += 0.375f;
        c.expect(genSamePositions(meshes[pastedMesh], copiedMesh) && genSameUvs(meshes[pastedMesh], copiedMesh),
                 "pasted geometry and UVs stay independent after source editing");
        MaterialRecord edited = scene.materials()[material];
        edited.h = 32.5;
        edited.rough = 91.25;
        scene.updateMaterial(material, edited);
        const u32 pastedMaterial = scene.effectiveMaterialId(pastedId);
        c.require(pastedMaterial < scene.materials().size(), "pasted material remains valid");
        c.expect(scene.materials()[pastedMaterial].toParamsArray() == copiedMaterial,
                 "pasted appearance stays independent when original material is later edited");
        c.expect(scene.undoDepth() == 1, "Paste is one history entry");
        c.expect(scene.undo(), "Paste Undo succeeds after source edits");
        c.expect(!scene.findByGuid(pastedGuid).isValid(), "Paste Undo removes the pasted root");
        c.expect(scene.redo(), "Paste Redo succeeds");
        c.require(scene.findByGuid(pastedGuid).isValid(), "Paste Redo restores stable identity");
        c.expect(genSamePositions(meshes[pastedMesh], copiedMesh), "Paste Redo retains independent geometry");
    });

    c.run("generators/clipboard-freezes-copy-time-data-before-paste", [&] {
        SceneStore scene;
        SceneClipboard clipboard;
        std::vector<CanonicalMesh> meshes{primitives::makeCube(1.0f, 2.0f, 3.0f)};
        genInstallCloneCallback(scene, meshes);
        const EntityId source = genMeshNode(scene, meshes, 0, "Before Copy", {},
            Mat4d::translation({0.125, 3.5, -2.75}));
        const u32 material = genMaterial(scene, "Copied material", 123.5);
        scene.setEntityMaterial(source, material);
        scene.evaluateHierarchy(jobs);
        const CanonicalMesh beforeCopy = meshes[0];
        const Mat4d beforeWorld = worldOf(scene, source);
        const auto beforeMaterial = scene.materials()[material].toParamsArray();
        scene.selectSingle(source);
        c.require(clipboard.copySelected(scene), "Copy succeeds before source edits");
        scene.setName(source, "After Copy");
        scene.setLocalTransform(source, Mat4d::translation({100, 200, 300}));
        meshes[0].positions[0].z += 12.0f;
        MaterialRecord edited = scene.materials()[material];
        edited.h = 299.0;
        scene.updateMaterial(material, edited);
        scene.evaluateHierarchy(jobs);
        const auto pasted = clipboard.paste(scene);
        c.require(pasted.size() == 1, "Paste succeeds after source edits");
        scene.evaluateHierarchy(jobs);
        const EntityId copy = pasted[0];
        c.expect(scene.names()[scene.toDense(copy)] == "Before Copy", "clipboard freezes source-time name");
        c.expect(nearMatrix(worldOf(scene, copy), beforeWorld), "clipboard freezes source-time world matrix");
        c.expect(genSamePositions(meshes.at(scene.meshIndices()[scene.toDense(copy)]), beforeCopy),
                 "clipboard freezes geometry at Copy, before later source edits and Paste");
        const u32 pastedMaterial = scene.effectiveMaterialId(copy);
        c.require(pastedMaterial < scene.materials().size(), "pasted source-time material is valid");
        c.expect(scene.materials()[pastedMaterial].toParamsArray() == beforeMaterial,
                 "clipboard freezes appearance at Copy, before later material edits and Paste");
        const Guid128 firstGuid = guidOf(scene, copy);
        const auto second = clipboard.paste(scene);
        c.require(second.size() == 1, "same clipboard supports a repeated Paste");
        c.expect(guidOf(scene, second[0]) != firstGuid, "repeated Paste allocates a fresh GUID");
        const u32 firstMesh = scene.meshIndices()[scene.toDense(copy)];
        const u32 secondMesh = scene.meshIndices()[scene.toDense(second[0])];
        c.expect(firstMesh != secondMesh, "repeated pastes own independent canonical mesh slots");
        const CanonicalMesh secondBeforeEdit = meshes.at(secondMesh);
        meshes.at(firstMesh).positions[0].x -= 5.0f;
        c.expect(genSamePositions(meshes.at(secondMesh), secondBeforeEdit), "editing one paste does not change another");
    });

    c.run("generators/clipboard-survives-deleted-source-parent", [&] {
        SceneStore scene;
        SceneClipboard clipboard;
        std::vector<CanonicalMesh> meshes{primitives::makeCube()};
        genInstallCloneCallback(scene, meshes);
        const EntityId parent = genNode(scene, EntityKind::Group, "Delete me", {},
            Mat4d::trs({4, -2, 8}, {0.1, 0.2, 0.3}, {2, 3, 4}));
        const EntityId source = genMeshNode(scene, meshes, 0, "Survivor", parent,
            Mat4d::translation({0.25, 0.5, 0.75}));
        scene.evaluateHierarchy(jobs);
        const Mat4d copiedWorld = worldOf(scene, source);
        scene.selectSingle(source);
        c.require(clipboard.copySelected(scene), "Copy captures a child in a transformed parent");
        const std::array<EntityId, 1> deleted{parent};
        c.require(scene.deleteEntitiesWithUndo(deleted, true), "source hierarchy can be deleted");
        c.expect(scene.count() == 0, "source hierarchy is gone");
        const auto pasted = clipboard.paste(scene);
        c.require(pasted.size() == 1, "Paste works after the entire source hierarchy is deleted");
        scene.evaluateHierarchy(jobs);
        c.expect(nearMatrix(worldOf(scene, pasted[0]), copiedWorld), "deleted parent cannot change pasted world placement");
        clipboard.clear();
        const u32 historyBefore = scene.undoDepth();
        c.expect(clipboard.empty() && clipboard.paste(scene).empty(), "cleared clipboard pastes nothing");
        c.expect(scene.undoDepth() == historyBefore, "empty Paste does not push history");
        scene.clearSelection();
        c.expect(!clipboard.copySelected(scene) && clipboard.empty(), "Copy with no selection stays empty");
    });
}

void genSymmetryWorkflows(Checks& c, JobSystem& jobs) {
    struct Axes { const char* name; bool x, y, z; std::size_t count; };
    const std::array<Axes, 5> modes{{{"X", true, false, false, 2},
                                   {"Y", false, true, false, 2},
                                   {"Z", false, false, true, 2},
                                   {"XY", true, true, false, 4},
                                   {"XYZ", true, true, true, 8}}};
    for (const auto& axes : modes) {
        c.run(std::string("generators/symmetry-") + axes.name + "-count-affine-and-winding", [&] {
            SceneStore scene;
            std::vector<CanonicalMesh> meshes{primitives::makeCube(1.0f, 2.0f, 3.0f)};
            EntityCreateDesc mirror{};
            mirror.kind = EntityKind::Symmetry;
            mirror.name = std::string("Mirror ") + axes.name;
            mirror.local = Mat4d::trs({1.25, -0.5, 0.75}, {0.15, -0.2, 0.25}, {1.0, 1.5, 0.75});
            mirror.symmetryParams.axisX = axes.x;
            mirror.symmetryParams.axisY = axes.y;
            mirror.symmetryParams.axisZ = axes.z;
            const EntityId symmetry = scene.createEntity(mirror);
            Mat4d childLocal = Mat4d::translation({2.5, 3.5, 4.5});
            childLocal.m[4] = 0.125; // Deliberate affine shear: no PSR decomposition oracle.
            const EntityId child = genMeshNode(scene, meshes, 0, "Asymmetric source", symmetry, childLocal);
            scene.setLocalPivot(child, Mat4d::translation({0.75, -0.125, 0.5}));
            scene.evaluateHierarchy(jobs);
            const auto occurrences = genOccurrences(scene, symmetry);
            c.require(occurrences.size() == axes.count, "enabled axes produce exactly 2^axisCount occurrences");
            std::size_t negative = 0;
            const Mat4d generatorWorld = worldOf(scene, symmetry);
            const Mat4d sourceWorld = worldOf(scene, child);
            for (std::size_t i = 0; i < occurrences.size(); ++i) {
                const auto& occurrence = occurrences[i];
                negative += occurrence.world.determinant3x3() < 0.0;
                c.expect(occurrence.ownerId == symmetry && occurrence.sourceId == child &&
                             occurrence.symmetrySourceId == child && occurrence.isSymmetryOccurrence,
                         "Symmetry occurrences keep owner and authored source identities");
                c.expect(nearMatrix(Mat4d::mulAffine(occurrence.sourceToOccurrence, sourceWorld), occurrence.world),
                         "Symmetry source-to-occurrence affine map reproduces world placement");
                unsigned activeBit = 0;
                Vec3d sign{1, 1, 1};
                if (axes.x) sign.x = (i & (std::size_t{1} << activeBit++)) ? -1.0 : 1.0;
                if (axes.y) sign.y = (i & (std::size_t{1} << activeBit++)) ? -1.0 : 1.0;
                if (axes.z) sign.z = (i & (std::size_t{1} << activeBit++)) ? -1.0 : 1.0;
                const Mat4d expected = Mat4d::mulAffine(generatorWorld,
                    Mat4d::mulAffine(Mat4d::scale(sign), childLocal));
                c.expect(nearMatrix(occurrence.world, expected), "mirror operates about generator origin without source-pivot subtraction");
            }
            c.expect(negative == axes.count / 2, "exactly half the full Symmetry occurrences have negative determinant");

            // Exercise the real CPU export winding path, not just determinant metadata.
            // A reflected closed shell must still have positive outward signed volume.
            std::vector<u8> stl;
            c.require(io::exportSceneToStlBytes(scene, meshes, stl, 1.0), "Symmetry occurrences export to real binary STL");
            const std::size_t trianglesPerCopy = meshes[0].indices.size() / 3;
            c.require(stl.size() == 84 + 50 * axes.count * trianglesPerCopy, "STL contains every generated triangle exactly once");
            u32 storedTriangleCount = 0;
            std::memcpy(&storedTriangleCount, stl.data() + 80, sizeof(storedTriangleCount));
            c.expect(storedTriangleCount == axes.count * trianglesPerCopy, "STL header count matches occurrence expansion");
            for (std::size_t copy = 0; copy < axes.count; ++copy) {
                double signedVolume = 0;
                for (std::size_t tri = 0; tri < trianglesPerCopy; ++tri) {
                    std::array<float, 12> record{};
                    std::memcpy(record.data(), stl.data() + 84 + 50 * (copy * trianglesPerCopy + tri), 48);
                    const Vec3d a{record[3], record[4], record[5]};
                    const Vec3d b{record[6], record[7], record[8]};
                    const Vec3d d{record[9], record[10], record[11]};
                    signedVolume += dot(a, cross(b, d)) / 6.0;
                }
                const double expectedVolume = 6.0 * std::abs(occurrences[copy].world.determinant3x3());
                c.expect(std::isfinite(signedVolume) && signedVolume > 0 &&
                             std::abs(signedVolume - expectedVolume) <= 1e-4 * expectedVolume,
                         "export corrects negative-determinant winding and preserves outward shell volume");
            }
            scene.setLocalPivot(child, Mat4d::translation({13, -17, 19}));
            c.expect(genSameOccurrences(occurrences, genOccurrences(scene, symmetry)), "changing source pivot cannot move Symmetry occurrences");
            auto params = *scene.symmetryParams(symmetry);
            params.keepOriginal = false;
            scene.setSymmetryParams(symmetry, params, true);
            c.expect(genOccurrences(scene, symmetry).size() == axes.count - 1, "keepOriginal=false removes only the original occurrence");
            c.expect(scene.undo(), "Symmetry parameter Undo succeeds");
            c.expect(genSameOccurrences(occurrences, genOccurrences(scene, symmetry)), "Symmetry Undo restores exact occurrence matrices");
            c.expect(scene.redo(), "Symmetry parameter Redo succeeds");
            c.expect(genOccurrences(scene, symmetry).size() == axes.count - 1, "Symmetry Redo restores reflected-only count");
        });
    }
}

void genClonerWorkflows(Checks& c, JobSystem& jobs) {
    const std::array<std::pair<ClonerMode, const char*>, 4> modes{{
        {ClonerMode::Grid, "grid"}, {ClonerMode::Linear, "linear"},
        {ClonerMode::Radial, "radial"}, {ClonerMode::Surface, "surface"}}};
    for (const auto& [mode, label] : modes) {
        c.run(std::string("generators/cloner-") + label + "-count-seed-and-history", [&] {
            SceneStore scene;
            std::vector<CanonicalMesh> meshes{primitives::makeCube(), primitives::makePlane(12, 14, 2, 2)};
            const EntityId target = genMeshNode(scene, meshes, 1, "Scatter target", {},
                Mat4d::trs({-2.0, 0.5, 3.0}, {0.1, 0.2, 0.3}, {1.5, 2.0, 0.75}));
            EntityCreateDesc desc{};
            desc.kind = EntityKind::Cloner;
            desc.name = label;
            desc.local = Mat4d::trs({3, -1, 2}, {0.2, -0.1, 0.3}, {1.0, 1.0, 1.0});
            desc.clonerParams.mode = mode;
            desc.clonerParams.countX = mode == ClonerMode::Grid ? 3 : 11;
            desc.clonerParams.countY = 2;
            desc.clonerParams.countZ = 2;
            desc.clonerParams.spacing = {1.25, 2.5, -0.75};
            desc.clonerParams.radius = 4.25;
            desc.clonerParams.targetGuid = guidOf(scene, target);
            desc.clonerParams.randomPos = {0.25, 0.5, 0.75};
            desc.clonerParams.randomAngleDeg = {12.5, 37.5, 7.5};
            desc.clonerParams.randomScale = {15, 20, 10};
            desc.clonerParams.uniformScale = false;
            desc.clonerParams.seed = 0x5EED1234u;
            const EntityId cloner = scene.createEntity(desc);
            const EntityId source = genMeshNode(scene, meshes, 0, "Clone source", cloner,
                Mat4d::trs({4, -3, 2}, {0.25, 0.3, -0.2}, {0.75, 1.25, 1.5}));
            scene.setLocalPivot(source, Mat4d::translation({0.5, 0.125, -0.25}));
            scene.evaluateHierarchy(jobs);
            scene.setSurfaceClonerMeshes(meshes);
            const auto initial = genOccurrences(scene, cloner);
            const std::size_t expectedCount = mode == ClonerMode::Grid ? 12 : 11;
            c.require(initial.size() == expectedCount, "Cloner returns its exact requested occurrence count");
            c.expect(genSameOccurrences(initial, genOccurrences(scene, cloner)), "repeated evaluation is bitwise deterministic for every matrix");
            scene.setClonerParams(cloner, desc.clonerParams, false);
            c.expect(genSameOccurrences(initial, genOccurrences(scene, cloner)), "reapplying identical Cloner parameters is bitwise deterministic");
            for (const auto& occurrence : initial) {
                c.expect(occurrence.ownerId == cloner && occurrence.sourceId == source && occurrence.meshIndex == 0,
                         "Cloner copies keep owner/source identity and canonical geometry sharing");
                c.expect(std::isfinite(occurrence.world.determinant3x3()) && occurrence.world.determinant3x3() > 0,
                         "randomized Cloner copy matrices remain finite and invertible");
            }
            auto changed = desc.clonerParams;
            changed.seed += 17;
            scene.setClonerParams(cloner, changed, true);
            const auto differentSeed = genOccurrences(scene, cloner);
            c.expect(differentSeed.size() == initial.size() && !genSameOccurrences(initial, differentSeed),
                     "changing seed changes generated placement without changing count");
            c.expect(scene.undoDepth() == 1, "Cloner parameter edit creates one Undo entry");
            c.expect(scene.undo(), "Cloner seed Undo succeeds");
            c.expect(genSameOccurrences(initial, genOccurrences(scene, cloner)), "seed Undo restores every exact occurrence matrix");
            c.expect(scene.redo(), "Cloner seed Redo succeeds");
            c.expect(genSameOccurrences(differentSeed, genOccurrences(scene, cloner)), "seed Redo restores every exact changed occurrence matrix");
            if (mode == ClonerMode::Linear || mode == ClonerMode::Surface) {
                // Grid centering and Radial angular spacing intentionally depend on Count;
                // Linear and area-sampled Surface have a fixed spatial prefix.
                changed.countX += 4;
                scene.setClonerParams(cloner, changed, false);
                const auto extended = genOccurrences(scene, cloner);
                c.expect(extended.size() == differentSeed.size() + 4, "increasing Count appends the requested copies");
                c.expect(genSameOccurrences(differentSeed, extended, differentSeed.size()), "Count increase preserves all existing Linear/Surface copy matrices");
            }
        });

        c.run(std::string("generators/cloner-") + label + "-input-world-preservation", [&] {
            SceneStore scene;
            std::vector<CanonicalMesh> meshes{primitives::makeCube(), primitives::makePlane(4, 4, 1, 1)};
            const EntityId target = genMeshNode(scene, meshes, 1, "Target");
            const EntityId parent = genNode(scene, EntityKind::Group, "Parent", {},
                Mat4d::trs({2, 3, -4}, {0.1, 0.2, 0.3}, {1.25, 0.75, 1.5}));
            const EntityId cloner = genNode(scene, EntityKind::Cloner, label, parent,
                Mat4d::translation({3, 4, 5}));
            auto params = *scene.clonerParams(cloner);
            params.mode = mode;
            params.countX = 3;
            params.countY = params.countZ = 1;
            params.targetGuid = guidOf(scene, target);
            scene.setClonerParams(cloner, params, false);
            const EntityId family = genNode(scene, EntityKind::Group, "Input family", cloner,
                Mat4d::trs({1, 2, 3}, {0.2, -0.3, 0.1}, {1, 1, 1}));
            const EntityId leaf = genMeshNode(scene, meshes, 0, "Input mesh", family,
                Mat4d::translation({-0.25, 0.5, 0.75}));
            scene.evaluateHierarchy(jobs);
            scene.setSurfaceClonerMeshes(meshes);
            const Mat4d familyWorld = worldOf(scene, family), leafWorld = worldOf(scene, leaf);
            Mat4d moved = Mat4d::trs({9, -8, 7}, {0.4, -0.2, 0.5}, {1.5, 0.5, 2.0});
            moved.m[4] += 0.125;
            scene.setLocalTransform(cloner, moved);
            scene.evaluateHierarchy(jobs);
            c.expect(nearMatrix(worldOf(scene, family), familyWorld), "Cloner distributor motion preserves authored input-family world frame");
            c.expect(nearMatrix(worldOf(scene, leaf), leafWorld), "Cloner distributor motion preserves authored input-descendant world frame");
            const Mat4d beforeDetach = worldOf(scene, family);
            const Mat4d beforeDetachLocal = localOf(scene, family);
            c.expect(scene.reparentEntity(family, parent, true, true), "input family can be detached from Cloner");
            scene.evaluateHierarchy(jobs);
            c.expect(nearMatrix(worldOf(scene, family), beforeDetach), "detaching Cloner input preserves its current full world frame");
            c.expect(scene.undo(), "input detachment Undo succeeds");
            c.expect(scene.parentOf(family) == cloner && sameMatrixBits(localOf(scene, family), beforeDetachLocal),
                     "input detachment Undo restores exact parent and local matrix");
        });
    }

    c.run("generators/cloner-alternates-whole-source-families", [&] {
        SceneStore scene;
        std::vector<CanonicalMesh> meshes{primitives::makeCube()};
        const EntityId cloner = genNode(scene, EntityKind::Cloner, "Families");
        auto params = *scene.clonerParams(cloner);
        params.mode = ClonerMode::Linear;
        params.countX = 5;
        params.spacing = {3, 0, 0};
        scene.setClonerParams(cloner, params);
        const EntityId family = genNode(scene, EntityKind::Group, "Two-mesh family", cloner);
        const EntityId a = genMeshNode(scene, meshes, 0, "A", family, Mat4d::translation({0, 1, 0}));
        const EntityId b = genMeshNode(scene, meshes, 0, "B", family, Mat4d::translation({0, 3, 0}));
        const EntityId single = genMeshNode(scene, meshes, 0, "Single family", cloner);
        scene.evaluateHierarchy(jobs);
        const auto occurrences = genOccurrences(scene, cloner);
        const std::array<EntityId, 8> expectedSources{a, b, single, a, b, single, a, b};
        c.require(occurrences.size() == expectedSources.size(), "five alternating copies expand families as 2+1+2+1+2 meshes");
        for (std::size_t i = 0; i < occurrences.size(); ++i)
            c.expect(occurrences[i].sourceId == expectedSources[i], "Cloner alternates top-level families without splitting their descendants");
        for (const std::size_t first : {std::size_t{0}, std::size_t{3}, std::size_t{6}}) {
            const Vec3d separation = occurrences[first + 1].world.translationVec() - occurrences[first].world.translationVec();
            c.expect(length(separation - Vec3d{0, 2, 0}) <= 1e-9, "each multi-mesh source family preserves internal placement");
        }
    });

    for (const u8 distribution : {u8{1}, u8{2}, u8{3}}) {
        const char* label = distribution == 1 ? "vertex" : distribution == 2 ? "edge" : "poisson";
        c.run(std::string("generators/cloner-surface-") + label + "-sampling", [&] {
            SceneStore scene;
            std::vector<CanonicalMesh> meshes{primitives::makeCube(), primitives::makePlane(8, 10, 1, 1)};
            const EntityId target = genMeshNode(scene, meshes, 1, "Surface");
            const EntityId cloner = genNode(scene, EntityKind::Cloner, "Surface samples");
            auto params = *scene.clonerParams(cloner);
            params.mode = ClonerMode::Surface;
            params.countX = 9;
            params.targetGuid = guidOf(scene, target);
            params.surfaceDistribution = distribution;
            params.poissonRadius = 0.1;
            params.seed = 719;
            scene.setClonerParams(cloner, params);
            genMeshNode(scene, meshes, 0, "Source", cloner);
            scene.evaluateHierarchy(jobs);
            scene.setSurfaceClonerMeshes(meshes);
            const auto occurrences = genOccurrences(scene, cloner);
            const std::size_t expected = distribution == 1 ? 4 : distribution == 2 ? 5 : 9;
            c.require(occurrences.size() == expected, "Surface mode produces exact unique-vertex/unique-edge/Poisson fixture count");
            c.expect(genSameOccurrences(occurrences, genOccurrences(scene, cloner)), "Surface distribution is deterministic across all occurrence matrices");
            for (std::size_t i = 0; i < occurrences.size(); ++i) {
                const Mat4d& frame = occurrences[i].world;
                const Vec3d p = frame.translationVec();
                c.expect(std::abs(p.y) <= 1e-9 && std::abs(p.x) <= 4.0 + 1e-9 && std::abs(p.z) <= 5.0 + 1e-9,
                         "Surface samples stay on and inside the target plane");
                c.expect(length(frame.transformVector({0, 1, 0}) - Vec3d{0, 1, 0}) <= 1e-9,
                         "Surface sample +Y points along the outward plane normal");
                if (distribution == 3) {
                    for (std::size_t j = 0; j < i; ++j)
                        c.expect(length(p - occurrences[j].world.translationVec()) >= params.poissonRadius - 1e-9,
                                 "Poisson copies respect requested minimum separation");
                }
            }
        });
    }
}

void genConstraintWorkflows(Checks& c, JobSystem& jobs) {
    c.run("generators/instance-cancels-source-placement-about-pivot", [&] {
        SceneStore scene;
        std::vector<CanonicalMesh> meshes{primitives::makeCube()};
        const EntityId sourceParent = genNode(scene, EntityKind::Group, "Source parent", {},
            Mat4d::trs({3, 4, 5}, {0.2, 0.4, -0.3}, {2.0, 0.5, 1.5}));
        Mat4d sourceLocal = Mat4d::trs({-2, 1, 0.25}, {0.3, -0.2, 0.1}, {0.75, 1.25, 1.5});
        sourceLocal.m[4] += 0.25;
        const EntityId source = genMeshNode(scene, meshes, 0, "Source", sourceParent, sourceLocal);
        const Mat4d sourcePivot = Mat4d::trs({0.125, -0.5, 0.75}, {0.2, -0.1, 0.3}, {1, 1, 1});
        scene.setLocalPivot(source, sourcePivot);
        const EntityId instanceParent = genNode(scene, EntityKind::Group, "Instance parent", {},
            Mat4d::trs({-7, 2, 4}, {-0.1, 0.2, 0.1}, {1.5, 0.75, 2}));
        const EntityId instance = genNode(scene, EntityKind::Instance, "Placed instance", instanceParent,
            Mat4d::trs({1.5, 2.5, -3.5}, {0.1, -0.2, 0.3}, {1, 1, 1}));
        scene.setInstanceParams(instance, InstanceParams{guidOf(scene, source), {}});
        scene.evaluateHierarchy(jobs);
        auto occurrence = genOccurrences(scene, instance);
        c.require(occurrence.size() == 1, "Instance emits one source occurrence");
        const Mat4d expected = Mat4d::mulAffine(worldOf(scene, instance), Mat4d::inverseAffine(sourcePivot));
        c.expect(nearMatrix(occurrence[0].world, expected), "Instance cancels source and ancestor affine placement about source pivot");
        scene.setLocalTransform(sourceParent, Mat4d::trs({25, -12, 33}, {-0.3, 0.5, 0.2}, {0.75, 2, 1.25}));
        scene.setLocalTransform(source, Mat4d::trs({-9, 8, 7}, {0.1, 0.2, 0.3}, {2, 3, 4}));
        scene.evaluateHierarchy(jobs);
        occurrence = genOccurrences(scene, instance);
        c.require(occurrence.size() == 1, "Instance survives source/ancestor motion");
        c.expect(nearMatrix(occurrence[0].world, expected), "moving source and source parent cannot move its independent Instance");
        const Mat4d sourceWorldBeforePivot = worldOf(scene, source);
        const Mat4d changedPivot = Mat4d::trs({-0.5, 0.25, 1.0}, {-0.3, 0.2, 0.1}, {1, 1, 1});
        scene.setLocalPivot(source, changedPivot);
        scene.evaluateHierarchy(jobs);
        occurrence = genOccurrences(scene, instance);
        c.require(occurrence.size() == 1, "Instance survives source pivot edit");
        c.expect(nearMatrix(occurrence[0].world,
                             Mat4d::mulAffine(worldOf(scene, instance), Mat4d::inverseAffine(changedPivot))),
                 "Instance updates source pivot cancellation after pivot editing");
        c.expect(sameMatrixBits(worldOf(scene, source), sourceWorldBeforePivot), "source pivot edit does not move source world geometry");
    });

    c.run("generators/target-plus-x-pivot-alignment-and-stretch", [&] {
        SceneStore scene;
        const EntityId parent = genNode(scene, EntityKind::Group, "Parent", {},
            Mat4d::trs({2, -1, 3}, {0.2, -0.3, 0.1}, {1.25, 0.75, 1.5}));
        Mat4d ownerLocal = Mat4d::trs({1, 2, -3}, {0.15, 0.2, -0.25}, {1.5, 0.5, 2});
        ownerLocal.m[4] += 0.125;
        const EntityId owner = genNode(scene, EntityKind::Group, "Aimed object", parent, ownerLocal);
        const EntityId sibling = genNode(scene, EntityKind::Group, "Unrelated sibling", parent,
            Mat4d::translation({-3, 4, 5}));
        const EntityId descendant = genNode(scene, EntityKind::Group, "Aimed descendant", owner,
            Mat4d::translation({0.25, 0.5, 0.75}));
        const Mat4d pivot = Mat4d::trs({0.3, -0.2, 0.4}, {0.2, -0.1, 0.3}, {1, 1, 1});
        scene.setLocalPivot(owner, pivot);
        scene.evaluateHierarchy(jobs);
        const Mat4d beforeWorld = worldOf(scene, owner), beforeParent = worldOf(scene, parent), beforeSibling = worldOf(scene, sibling);
        const Vec3d beforePivotPosition = Mat4d::mulAffine(beforeWorld, pivot).translationVec();
        const EntityId target = genNode(scene, EntityKind::Target, "Aim locator", {}, Mat4d::translation({-8, 11, 13}));
        scene.setTargetParams(target, TargetParams{guidOf(scene, owner)});
        scene.evaluateHierarchy(jobs);
        const Mat4d constrained = worldOf(scene, owner);
        const Mat4d pivotWorld = Mat4d::mulAffine(constrained, pivot);
        const Vec3d expectedX = normalize(worldOf(scene, target).translationVec() - pivotWorld.translationVec());
        c.expect(length(normalize(pivotWorld.transformVector({1, 0, 0})) - expectedX) <= 1e-9,
                 "Target aligns the constrained object's pivot +X with locator direction");
        c.expect(length(pivotWorld.translationVec() - beforePivotPosition) <= 1e-9, "Target rotation preserves pivot world position");
        c.expect(sameMatrixBits(localOf(scene, owner), ownerLocal), "Target leaves authored local affine matrix unchanged");
        c.expect(sameMatrixBits(worldOf(scene, parent), beforeParent) && sameMatrixBits(worldOf(scene, sibling), beforeSibling),
                 "Target leaves its object's parent and unrelated sibling unchanged");
        for (unsigned a = 0; a < 3; ++a) {
            for (unsigned b = 0; b < 3; ++b) {
                const Vec3d oldA{beforeWorld.m[4 * a], beforeWorld.m[4 * a + 1], beforeWorld.m[4 * a + 2]};
                const Vec3d oldB{beforeWorld.m[4 * b], beforeWorld.m[4 * b + 1], beforeWorld.m[4 * b + 2]};
                const Vec3d newA{constrained.m[4 * a], constrained.m[4 * a + 1], constrained.m[4 * a + 2]};
                const Vec3d newB{constrained.m[4 * b], constrained.m[4 * b + 1], constrained.m[4 * b + 2]};
                c.expect(std::abs(dot(oldA, oldB) - dot(newA, newB)) <= 1e-9, "Target preserves full stretch/shear Gram matrix");
            }
        }
        c.expect(nearMatrix(worldOf(scene, descendant), Mat4d::mulAffine(constrained, localOf(scene, descendant))),
                 "Target propagates constrained world frame to its descendants");
        scene.evaluateHierarchy(jobs);
        c.expect(nearMatrix(worldOf(scene, owner), constrained), "repeated Target evaluation does not drift");
        c.expect(scene.setEnabledWithUndo(target, false), "Target can be disabled through Undo-aware mutation");
        scene.evaluateHierarchy(jobs);
        c.expect(nearMatrix(worldOf(scene, owner), beforeWorld), "disabling Target restores the object's authored orientation");
    });

    for (const bool antiparallel : {false, true}) {
        c.run(antiparallel ? "generators/target-antiparallel-plus-x" : "generators/target-coincident-pivot", [&] {
            SceneStore scene;
            const EntityId owner = genNode(scene, EntityKind::Group, "Owner");
            const EntityId target = genNode(scene, EntityKind::Target, "Target", {},
                Mat4d::translation(antiparallel ? Vec3d{-5, 0, 0} : Vec3d{0, 0, 0}));
            scene.setTargetParams(target, TargetParams{guidOf(scene, owner)});
            scene.evaluateHierarchy(jobs);
            const Mat4d world = worldOf(scene, owner);
            c.expect(std::isfinite(world.determinant3x3()) && std::abs(world.determinant3x3() - 1.0) <= 1e-9,
                     "degenerate aim case retains finite rigid basis");
            if (antiparallel) {
                c.expect(length(world.transformVector({1, 0, 0}) - Vec3d{-1, 0, 0}) <= 1e-9,
                         "180-degree Target aim aligns +X without zero cross-product failure");
            } else {
                c.expect(nearMatrix(world, Mat4d::identity()), "coincident Target and pivot leave authored orientation unchanged");
            }
        });
    }
}

void genBakeWorkflows(Checks& c, JobSystem& jobs) {
    c.run("generators/make-editable-paramspline-placement-material-and-history", [&] {
        SceneStore scene;
        const EntityId parent = genNode(scene, EntityKind::Group, "Parent", {},
            Mat4d::trs({2, 3, 4}, {0.1, 0.2, 0.3}, {1.25, 0.75, 1.5}));
        const u32 material = genMaterial(scene, "Spline material", 185);
        EntityCreateDesc desc{};
        desc.kind = EntityKind::ParamSpline;
        desc.name = "Square profile";
        desc.parent = parent;
        desc.local = Mat4d::trs({0.25, -0.5, 0.75}, {0.2, 0.1, -0.3}, {1, 2, 3});
        desc.pivot = Mat4d::translation({0.125, 0.25, -0.5});
        desc.materialId = material;
        desc.paramSplineDesc.shape = SplineShapeType::Square;
        desc.paramSplineDesc.side1 = 2;
        desc.paramSplineDesc.side2 = 3;
        const EntityId source = scene.createEntity(desc);
        scene.evaluateHierarchy(jobs);
        const Mat4d beforeWorld = worldOf(scene, source);
        const auto baked = scene.bakeGeneratorToEntities(source, true);
        c.require(baked.size() == 1, "parametric profile produces one editable spline");
        const EntityId editable = baked[0];
        const Guid128 editableGuid = guidOf(scene, editable);
        c.expect(scene.kinds()[scene.toDense(editable)] == EntityKind::Spline, "parametric profile becomes editable Spline authoring");
        c.require(scene.splineData(editable) != nullptr, "editable spline has an authored cage");
        const auto& cage = scene.splineData(editable)->cage;
        c.expect(cage.vertices.size() == 4 && cage.segments.size() == 4, "Square Make Editable retains exact four-sided cage");
        c.expect(scene.parentOf(editable) == parent && sameMatrixBits(localOf(scene, editable), desc.local),
                 "profile Make Editable preserves exact parent and local matrix");
        c.expect(sameMatrixBits(pivotOf(scene, editable), desc.pivot), "profile Make Editable preserves exact pivot");
        c.expect(scene.effectiveMaterialId(editable) == material, "profile Make Editable preserves its assigned material");
        scene.evaluateHierarchy(jobs);
        c.expect(nearMatrix(worldOf(scene, editable), beforeWorld), "profile Make Editable preserves world placement");
        c.expect((scene.flags()[scene.toDense(source)] & kEntityEnabled) == 0, "profile source is disabled after Make Editable");
        c.expect(scene.undoDepth() == 1, "profile Make Editable is one Undo entry");
        c.expect(scene.undo(), "profile Make Editable Undo succeeds");
        c.expect(!scene.findByGuid(editableGuid).isValid() && (scene.flags()[scene.toDense(source)] & kEntityEnabled),
                 "profile Undo removes editable output and re-enables parametric source");
        c.expect(scene.redo(), "profile Make Editable Redo succeeds");
        const EntityId restored = scene.findByGuid(editableGuid);
        c.require(scene.isAlive(restored), "profile Redo restores editable GUID");
        c.expect(scene.splineData(restored) && scene.splineData(restored)->cage.vertices.size() == 4,
                 "profile Redo restores the authored cage");
    });

    c.run("generators/make-editable-paramsolid-frozen-geometry-and-history", [&] {
        SceneStore scene;
        std::vector<CanonicalMesh> meshes;
        genInstallCloneCallback(scene, meshes);
        const EntityId parent = genNode(scene, EntityKind::Group, "Parent", {}, Mat4d::translation({4, -2, 3}));
        EntityCreateDesc desc{};
        desc.kind = EntityKind::ParamSolid;
        desc.name = "Parametric cube";
        desc.parent = parent;
        desc.local = Mat4d::trs({0.25, 0.5, 0.75}, {0.1, -0.2, 0.3}, {1.25, 0.75, 1.5});
        desc.pivot = Mat4d::translation({0.125, -0.25, 0.5});
        desc.materialId = genMaterial(scene, "Solid material", 205);
        desc.paramSolidDesc.sizeX = 2;
        desc.paramSolidDesc.sizeY = 3;
        desc.paramSolidDesc.sizeZ = 4;
        const EntityId source = scene.createEntity(desc);
        scene.evaluateHierarchy(jobs);
        std::vector<u32> rebuilt;
        scene.evaluateCadGenerators(meshes, rebuilt);
        c.require(scene.meshIndices()[scene.toDense(source)] < meshes.size(), "CPU evaluates the real parametric cube");
        const Mat4d beforeWorld = worldOf(scene, source);
        const auto baked = scene.bakeGeneratorToEntities(source, true);
        c.require(baked.size() == 1, "solid Make Editable returns one mesh");
        const Guid128 editableGuid = guidOf(scene, baked[0]);
        const u32 bakedMeshIndex = scene.meshIndices()[scene.toDense(baked[0])];
        c.require(bakedMeshIndex < meshes.size(), "solid editable mesh exists");
        const CanonicalMesh frozen = meshes[bakedMeshIndex];
        c.expect(scene.kinds()[scene.toDense(baked[0])] == EntityKind::Mesh, "solid Make Editable exposes an editable polygon mesh");
        c.expect(sameMatrixBits(localOf(scene, baked[0]), desc.local) && sameMatrixBits(pivotOf(scene, baked[0]), desc.pivot),
                 "solid Make Editable preserves exact authored local and pivot matrices");
        c.expect(scene.effectiveMaterialId(baked[0]) == desc.materialId, "solid Make Editable preserves assigned material");
        scene.evaluateHierarchy(jobs);
        c.expect(nearMatrix(worldOf(scene, baked[0]), beforeWorld), "solid Make Editable preserves full world placement");
        c.expect(scene.undoDepth() == 1 && scene.undo(), "solid Make Editable is one reversible history entry");
        c.expect(!scene.findByGuid(editableGuid).isValid() && (scene.flags()[scene.toDense(source)] & kEntityEnabled),
                 "solid Undo removes output and re-enables source");
        c.expect(scene.redo(), "solid Make Editable Redo succeeds");
        c.require(scene.findByGuid(editableGuid).isValid(), "solid Redo restores editable identity");

        // Shared buffers are allowed until an actual edit. A real reevaluation of
        // the retained source must not overwrite the already baked polygon owner.
        auto changed = *scene.paramSolidDesc(source);
        changed.sizeX = 7;
        scene.setParamSolidDesc(source, changed);
        scene.setEnabled(source, true);
        scene.evaluateCadGenerators(meshes, rebuilt);
        const EntityId editable = scene.findByGuid(editableGuid);
        c.expect(genSamePositions(meshes.at(scene.meshIndices()[scene.toDense(editable)]), frozen),
                 "baked mesh remains frozen when source is re-enabled and regenerated with different parameters");
    });

    for (const EntityKind kind : {EntityKind::Instance, EntityKind::Cloner}) {
        c.run(kind == EntityKind::Instance ? "generators/make-editable-instance-occurrence-placement" :
                                            "generators/make-editable-cloner-occurrence-placement", [&] {
            SceneStore scene;
            std::vector<CanonicalMesh> meshes{primitives::makeCube()};
            genInstallCloneCallback(scene, meshes);
            const EntityId parent = genNode(scene, EntityKind::Group, "Parent", {},
                Mat4d::trs({3, 4, -5}, {0.2, -0.1, 0.3}, {1.5, 0.75, 1.25}));
            const EntityId generator = genNode(scene, kind, "Generator", parent,
                Mat4d::trs({0.5, -0.25, 0.75}, {-0.2, 0.1, 0.3}, {1.25, 1.5, 0.75}));
            const EntityId source = genMeshNode(scene, meshes, 0, "Source",
                kind == EntityKind::Instance ? EntityId::invalid() : generator,
                Mat4d::translation({2, -3, 4}));
            scene.setLocalPivot(source, Mat4d::translation({0.25, 0.5, -0.125}));
            if (kind == EntityKind::Instance) {
                scene.setInstanceParams(generator, InstanceParams{guidOf(scene, source), {}});
            } else {
                auto params = *scene.clonerParams(generator);
                params.mode = ClonerMode::Radial;
                params.countX = 5;
                params.radius = 3.25;
                scene.setClonerParams(generator, params);
            }
            scene.evaluateHierarchy(jobs);
            const auto before = genOccurrences(scene, generator);
            c.require(before.size() == (kind == EntityKind::Instance ? 1u : 5u), "fixture has exact expected source occurrence count");
            const auto baked = scene.bakeGeneratorToEntities(generator, true);
            c.require(baked.size() == 1, "Make Editable returns a single selected result root");
            const Guid128 bakedGuid = guidOf(scene, baked[0]);
            c.expect(scene.selectedRoots() == baked, "Make Editable selects its result root");
            scene.evaluateHierarchy(jobs);
            std::vector<EntityId> bakedMeshes;
            for (EntityId id : scene.subtreeOf(baked[0]))
                if (scene.kinds()[scene.toDense(id)] == EntityKind::Mesh) bakedMeshes.push_back(id);
            c.require(bakedMeshes.size() == before.size(), "Make Editable retains every evaluated mesh occurrence");
            for (std::size_t i = 0; i < before.size(); ++i) {
                c.expect(nearMatrix(worldOf(scene, bakedMeshes[i]), before[i].world), "baked mesh exactly preserves occurrence world placement within 1e-9");
                c.expect(scene.meshIndices()[scene.toDense(bakedMeshes[i])] < meshes.size(), "baked occurrence references real canonical geometry");
            }
            c.expect((scene.flags()[scene.toDense(generator)] & kEntityEnabled) == 0, "Make Editable disables original generator");
            c.expect(scene.undoDepth() == 1 && scene.undo(), "generator Make Editable is one Undo action");
            c.expect(!scene.findByGuid(bakedGuid).isValid() && (scene.flags()[scene.toDense(generator)] & kEntityEnabled),
                     "generator Undo removes baked subtree and re-enables source");
            c.expect(scene.redo(), "generator Make Editable Redo succeeds");
            const EntityId restored = scene.findByGuid(bakedGuid);
            c.require(scene.isAlive(restored), "generator Redo restores the same result GUID");
            scene.evaluateHierarchy(jobs);
            std::size_t index = 0;
            for (EntityId id : scene.subtreeOf(restored)) {
                if (scene.kinds()[scene.toDense(id)] != EntityKind::Mesh) continue;
                c.expect(index < before.size() && nearMatrix(worldOf(scene, id), before[index].world),
                         "generator Redo restores each baked occurrence's world matrix");
                ++index;
            }
            c.expect(index == before.size(), "generator Redo restores exact baked mesh count");
        });
    }

    c.run("generators/make-editable-instance-keeps-authoring-hierarchy", [&] {
        SceneStore scene;
        std::vector<CanonicalMesh> meshes{primitives::makeCube()};
        genInstallCloneCallback(scene, meshes);
        const EntityId root = genNode(scene, EntityKind::Group, "Assembly definition");
        const EntityId nested = genNode(scene, EntityKind::Group, "Nested authoring", root);
        genMeshNode(scene, meshes, 0, "Body", nested);
        EntityCreateDesc profile{};
        profile.kind = EntityKind::ParamSpline;
        profile.name = "Editable profile parameters";
        profile.parent = nested;
        profile.paramSplineDesc.shape = SplineShapeType::Square;
        profile.paramSplineDesc.side1 = 2.25;
        profile.paramSplineDesc.side2 = 3.5;
        scene.createEntity(profile);
        const EntityId instance = genNode(scene, EntityKind::Instance, "Assembly placement", {},
            Mat4d::translation({5, 6, 7}));
        scene.setInstanceParams(instance, InstanceParams{guidOf(scene, root), {}});
        scene.evaluateHierarchy(jobs);
        const auto baked = scene.bakeGeneratorToEntities(instance, true);
        c.require(baked.size() == 1, "Instance unpack returns a result root");
        const auto tree = scene.subtreeOf(baked[0]);
        std::size_t groups = 0, profiles = 0, bodies = 0;
        bool profileParamsPreserved = false;
        for (EntityId id : tree) {
            const EntityKind type = scene.kinds()[scene.toDense(id)];
            groups += type == EntityKind::Group;
            bodies += type == EntityKind::Mesh;
            profiles += type == EntityKind::ParamSpline;
            if (const auto* params = scene.paramSplineDesc(id))
                profileParamsPreserved = params->shape == SplineShapeType::Square &&
                    params->side1 == 2.25 && params->side2 == 3.5;
        }
        c.expect(groups == 2 && bodies == 1 && profiles == 1 && tree.size() == 4,
                 "Instance Make Editable retains nested Group/Mesh/ParamSpline authoring hierarchy");
        c.expect(profileParamsPreserved, "Instance Make Editable retains parametric source authoring rather than only rendered mesh occurrences");
        c.expect(scene.isAlive(root) && scene.childrenOf(nested).size() == 2, "unpacking Instance leaves external source definition intact");
    });
}

void runGeneratorWorkflows(Checks& c, JobSystem& jobs) {
    genCopyWorkflows(c, jobs);
    genSymmetryWorkflows(c, jobs);
    genClonerWorkflows(c, jobs);
    genConstraintWorkflows(c, jobs);
    genBakeWorkflows(c, jobs);
}
// END GENERATOR WORKFLOWS

// BEGIN HISTORY WORKFLOWS
// The history oracle is independent of EntitySnapshot and of the HASH encoder.
// It compares all authored fields exercised below, by stable GUID. Runtime
// handles/dense slots, preview caches, selection, generated surfaces and sampled
// ParamSpline cages are not persisted authoring. Child order is checked apart
// from content so an order regression cannot hide lost transforms or geometry.
using HistoryBytes = std::vector<u8>;

template<class T>
void historyScalar(HistoryBytes& bytes, const T& value) {
    const auto* begin = reinterpret_cast<const u8*>(&value);
    bytes.insert(bytes.end(), begin, begin + sizeof(value));
}

void historyString(HistoryBytes& bytes, std::string_view value) {
    historyScalar(bytes, static_cast<u64>(value.size()));
    bytes.insert(bytes.end(), value.begin(), value.end());
}

void historyGuid(HistoryBytes& bytes, Guid128 value) {
    historyScalar(bytes, value.lo);
    historyScalar(bytes, value.hi);
}

void historyMatrix(HistoryBytes& bytes, const Mat4d& matrix) {
    for (double value : matrix.m) historyScalar(bytes, value);
}

struct HistoryState {
    std::map<std::string, HistoryBytes> fields;
    std::map<std::string, std::vector<Guid128>> order;
    std::map<std::string, Mat4d> worlds;
};

Guid128 historyMaterialGuid(const SceneStore& scene, u32 index) {
    return index < scene.materials().size() ? scene.materials()[index].uid : Guid128{};
}

HistoryBytes historySolidParameters(const parametric::ParamSolidDesc& p) {
    HistoryBytes b;
    historyScalar(b, static_cast<u8>(p.shape));
    for (double x : {p.sizeX, p.sizeY, p.sizeZ, p.diameter, p.outerDiameter,
                     p.innerDiameter, p.height, p.totalHeight, p.approxAngleDeg,
                     p.boltLength, p.unitScale}) historyScalar(b, x);
    historyString(b, p.hardwareType);
    historyString(b, p.hardwareSize);
    return b;
}

HistoryBytes historySplineParameters(const parametric::ParamSplineDesc& p) {
    HistoryBytes b;
    historyScalar(b, static_cast<u8>(p.shape));
    for (double x : {p.side1, p.side2, p.diameter, p.textHeight, p.startDiameter,
                     p.endDiameter, p.pitch, p.turns, p.moduleMm, p.boreDiameter,
                     p.approxAngleDeg, p.unitScale}) historyScalar(b, x);
    historyScalar(b, p.faces);
    historyScalar(b, p.teeth);
    historyString(b, p.text);
    historyString(b, p.pulleyProfile);
    return b;
}

HistoryState historyCapture(const SceneStore& scene,
                            std::span<const CanonicalMesh> meshes) {
    HistoryState state;
    historyScalar(state.fields["scene/display-unit"], scene.savedDisplayUnit());
    historyScalar(state.fields["scene/shading-mode"], scene.savedShadingMode());

    std::vector<EntityId> roots;
    for (EntityId id : scene.entityIds()) {
        const u32 slot = scene.toDense(id);
        const std::string key = "entity/" + guidText(guidOf(scene, id));
        auto& meta = state.fields[key + "/metadata"];
        historyString(meta, scene.names()[slot]);
        historyScalar(meta, static_cast<u8>(scene.kinds()[slot]));
        historyGuid(meta, guidOf(scene, scene.parentOf(id)));
        historyScalar(meta, static_cast<u8>(scene.flags()[slot] &
                                            (kEntityVisible | kEntityEnabled)));
        historyGuid(meta, historyMaterialGuid(scene, scene.materialIds()[slot]));
        historyMatrix(state.fields[key + "/local"], localOf(scene, id));
        historyMatrix(state.fields[key + "/pivot"], pivotOf(scene, id));
        state.worlds.emplace(key, worldOf(scene, id));
        auto& children = state.order[key];
        for (EntityId child : scene.childrenOf(id)) children.push_back(guidOf(scene, child));
        if (!scene.parentOf(id).isValid()) roots.push_back(id);

        if (const auto* p = scene.paramSolidDesc(id)) {
            state.fields[key + "/solid-parameters"] = historySolidParameters(*p);
        }
        if (const auto* p = scene.paramSplineDesc(id)) {
            state.fields[key + "/spline-parameters"] = historySplineParameters(*p);
        }
        // MeshIndex is an allocation detail, while polygon geometry is authored.
        // ParamSolid and ParamSpline outputs are deliberately checked via their
        // exact source parameters instead of incidental tessellation caches.
        if (scene.kinds()[slot] != EntityKind::Mesh) continue;
        const u32 mi = scene.meshIndices()[slot];
        auto& geometry = state.fields[key + "/polygon"];
        historyScalar(geometry, mi < meshes.size());
        if (mi >= meshes.size()) continue;
        const CanonicalMesh& mesh = meshes[mi];
        historyScalar(geometry, static_cast<u64>(mesh.positions.size()));
        for (const Vec3f p : mesh.positions) {
            historyScalar(geometry, p.x);
            historyScalar(geometry, p.y);
            historyScalar(geometry, p.z);
        }
        historyScalar(geometry, static_cast<u64>(mesh.indices.size()));
        for (u32 index : mesh.indices) historyScalar(geometry, index);
        historyScalar(geometry, mesh.creaseAngleDeg);
        historyScalar(geometry, mesh.hasAuthoredUv);
        if (mesh.hasAuthoredUv) {
            // HASH stores corner UVs; compare that same semantic domain, without
            // assuming a loader's chosen UV/shading alias allocation.
            for (u32 index : mesh.indices) {
                const bool valid = index < mesh.uvs.size();
                historyScalar(geometry, valid);
                if (valid) {
                    historyScalar(geometry, mesh.uvs[index].x);
                    historyScalar(geometry, mesh.uvs[index].y);
                }
            }
        }
        historyScalar(geometry, mesh.hasCustomUvProjection);
        if (mesh.hasCustomUvProjection) historyMatrix(geometry, mesh.uvProjectionMatrix);
        for (std::size_t face = 0; face < mesh.indices.size() / 3; ++face) {
            Guid128 material;
            if (face < mesh.triMaterialIds.size()) {
                const u16 paletteSlot = mesh.triMaterialIds[face];
                if (paletteSlot > 0 && paletteSlot <= mesh.materialPalette.size()) {
                    material = historyMaterialGuid(scene, mesh.materialPalette[paletteSlot - 1]);
                }
            }
            historyGuid(geometry, material);
        }
    }
    std::stable_sort(roots.begin(), roots.end(), [&](EntityId a, EntityId b) {
        return scene.siblingOrderOf(a) < scene.siblingOrderOf(b);
    });
    for (EntityId root : roots) state.order["scene/roots"].push_back(guidOf(scene, root));
    state.order.try_emplace("scene/roots");

    for (const MaterialRecord& material : scene.materials()) {
        const std::string key = "material/" + guidText(material.uid);
        state.order["scene/materials"].push_back(material.uid);
        historyString(state.fields[key + "/name"], material.name);
        auto& params = state.fields[key + "/parameters"];
        for (double value : material.toParamsArray()) historyScalar(params, value);
        historyScalar(params, material.isRuntimeExternal);
        auto& maps = state.fields[key + "/maps"];
        for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
            const u32 index = material.mapAssets[slot];
            historyGuid(maps, index < scene.textureAssets().size()
                                  ? scene.textureAssets()[index].uid : material.mapGuids[slot]);
        }
    }
    state.order.try_emplace("scene/materials");
    for (const TextureAssetRecord& asset : scene.textureAssets()) {
        const std::string key = "asset/" + guidText(asset.uid);
        state.order["scene/assets"].push_back(asset.uid);
        historyString(state.fields[key + "/path"], asset.path);
        state.fields[key + "/bytes"] = asset.encodedBytes;
    }
    state.order.try_emplace("scene/assets");
    return state;
}

template<class T>
std::string historyFirstDifference(const std::map<std::string, T>& actual,
                                   const std::map<std::string, T>& expected) {
    for (const auto& [key, value] : expected) {
        auto found = actual.find(key);
        if (found == actual.end()) return "missing " + key;
        if (found->second != value) return "changed " + key;
    }
    for (const auto& [key, value] : actual) {
        (void)value;
        if (!expected.contains(key)) return "extra " + key;
    }
    return {};
}

void historyCompare(Checks& c, const HistoryState& actual,
                     const HistoryState& expected, const std::string& context) {
    const std::string content = historyFirstDifference(actual.fields, expected.fields);
    c.expect(content.empty(), context + ": exact authored state; " + content);
    const std::string order = historyFirstDifference(actual.order, expected.order);
    c.expect(order.empty(), context + ": exact hierarchy/material order; " + order);
    bool worldsEqual = actual.worlds.size() == expected.worlds.size();
    std::string worldDifference;
    for (const auto& [key, matrix] : expected.worlds) {
        const auto found = actual.worlds.find(key);
        if (found == actual.worlds.end() || !nearMatrix(found->second, matrix)) {
            worldsEqual = false;
            worldDifference = key;
            break;
        }
    }
    c.expect(worldsEqual, context + ": world matrices within 1e-9; " + worldDifference);
}

void historyEvaluate(SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                     JobSystem& jobs) {
    scene.evaluateHierarchy(jobs);
    std::vector<u32> rebuilt;
    scene.evaluateCadGenerators(meshes, rebuilt, {}, {}, &jobs);
    scene.evaluateHierarchy(jobs);
}

void historyRoundTrip(Checks& c, SceneStore& scene,
                      std::vector<CanonicalMesh>& meshes, JobSystem& jobs,
                      const HistoryState& expected, const std::string& context,
                      bool compress = true) {
    const u32 beforeUndo = scene.undoDepth(), beforeRedo = scene.redoDepth();
    std::vector<u8> bytes;
    const bool exported = hash::exportSceneToHash(scene, meshes, bytes, 1.0, compress);
    if (!c.expect(exported, context + ": HASH export succeeds")) return;
    hash::HashDocument document;
    std::string error;
    const bool decoded = hash::decodeHashBytes(bytes, document, &error);
    if (!c.expect(decoded, context + ": actual binary HASH decode succeeds: " + error)) return;
    SceneStore imported;
    std::vector<CanonicalMesh> importedMeshes;
    hash::HashImportResult result;
    const bool loaded = hash::importHashToScene(document, imported, importedMeshes, jobs, result, 1.0);
    if (!c.expect(loaded, context + ": HASH import succeeds")) return;
    historyEvaluate(imported, importedMeshes, jobs);
    historyCompare(c, historyCapture(imported, importedMeshes), expected, context);
    c.expect(result.importedEntities == scene.count(), context + ": all entities imported");
    c.expect(imported.undoDepth() == 0 && imported.redoDepth() == 0 &&
                 imported.selectedCount() == 0,
             context + ": history and selection stay transient");
    c.expect(scene.undoDepth() == beforeUndo && scene.redoDepth() == beforeRedo,
             context + ": export leaves source history unchanged");
}

struct HistoryRng {
    u32 value;
    u32 next() {
        value ^= value << 13;
        value ^= value >> 17;
        value ^= value << 5;
        return value;
    }
    double signedFraction() { return (static_cast<int>(next() % 129u) - 64) / 8.0; }
};

Mat4d historyAffine(HistoryRng& rng) {
    Mat4d result = Mat4d::identity();
    result.m[0] = 1.0 + static_cast<double>(rng.next() % 4u) / 4.0;
    result.m[5] = 1.0 + static_cast<double>(rng.next() % 3u) / 4.0;
    result.m[10] = 1.0 + static_cast<double>(rng.next() % 5u) / 8.0;
    result.m[4] = rng.signedFraction() / 64.0;
    result.m[8] = rng.signedFraction() / 64.0;
    result.m[9] = rng.signedFraction() / 64.0;
    result.m[12] = rng.signedFraction();
    result.m[13] = rng.signedFraction();
    result.m[14] = rng.signedFraction();
    return result;
}

CanonicalMesh historyPanel(float width) {
    CanonicalMesh mesh;
    mesh.name = "Workflow panel";
    mesh.positions = {{0, 0, 0}, {width, 0, 0}, {width, 2, 0}, {0, 2, 0}};
    mesh.indices = {0, 1, 2, 0, 2, 3};
    mesh.uvs = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    mesh.hasAuthoredUv = true;
    mesh.hasCustomUvProjection = true;
    mesh.uvProjectionMatrix = Mat4d::translation({0.25, 0.5, 0.125});
    mesh.recomputeBounds();
    mesh.computeSmoothNormals();
    return mesh;
}

void historyCommitMatrix(SceneStore& scene, EntityId id,
                          const Mat4d& after, bool pivot) {
    TransformDeltaEntry delta;
    TransformDeltaEntry::Item item;
    item.id = id;
    item.beforeLocal = localOf(scene, id);
    item.afterLocal = pivot ? item.beforeLocal : after;
    item.beforePivot = pivotOf(scene, id);
    item.afterPivot = pivot ? after : item.beforePivot;
    item.affectsPivot = pivot;
    if (pivot) scene.setLocalPivot(id, after);
    else scene.setLocalTransform(id, after);
    delta.items.push_back(item);
    scene.commitTransformDelta(std::move(delta));
}

void runHistoryWorkflows(Checks& c, JobSystem& jobs) {
    c.run("history/hash-structured-guid-material-collision", [&] {
        SceneStore scene;
        std::vector<CanonicalMesh> meshes{historyPanel(3.0f)};
        constexpr u64 commonHigh = 0x7363656e652d7465ull;
        MaterialRecord a;
        a.uid = Guid128{1, commonHigh};
        a.name = "Paint A";
        a.h = 30;
        MaterialRecord b = a;
        b.uid = Guid128{12, commonHigh};
        b.name = "Paint B";
        b.h = 210;
        const u32 materialA = scene.addMaterial(a);
        const u32 materialB = scene.addMaterial(b);
        EntityCreateDesc first;
        first.guid = Guid128{4, commonHigh};
        first.name = "Part A";
        first.meshIndex = 0;
        first.localSphere = meshes[0].sphere;
        first.materialId = materialA;
        scene.createEntity(first);
        EntityCreateDesc second = first;
        second.guid = Guid128{9, commonHigh};
        second.name = "Part B";
        second.materialId = materialB;
        second.local = Mat4d::translation({4, 0, 0});
        scene.createEntity(second);
        c.require(scene.count() == 2 && scene.materials().size() == 2 &&
                      first.guid != second.guid && a.uid != b.uid &&
                      first.guid != a.uid && first.guid != b.uid &&
                      second.guid != a.uid && second.guid != b.uid,
                  "collision fixture has four distinct valid authored GUIDs");
        historyEvaluate(scene, meshes, jobs);
        const HistoryState expected = historyCapture(scene, meshes);
        // The valid pairs (owner=4, material=1) and (owner=9, material=12)
        // currently collide in synthesized material-tag IDs because 4^1=9^12.
        // Keep both failures active; successful future decoding must also pass
        // the complete scene round-trip oracle.
        historyRoundTrip(c, scene, meshes, jobs, expected,
                         "structured GUID material collision/uncompressed", false);
        historyRoundTrip(c, scene, meshes, jobs, expected,
                         "structured GUID material collision/compressed", true);
    });
    for (u32 sequence = 0; sequence < 50; ++sequence) {
        std::ostringstream caseName;
        caseName << "history/seed-" << std::setfill('0') << std::setw(3) << sequence;
        c.run(caseName.str(), [&, sequence] {
            const u32 seed = 0x53ce9a17u ^ ((sequence + 1u) * 0x9e3779b9u);
            HistoryRng rng{seed};
            const std::string context = "seed=" + std::to_string(seed);
            SceneStore scene;
            std::vector<CanonicalMesh> meshes{historyPanel(3.0f), historyPanel(5.0f)};
            scene.setCloneMeshCallback([&](u32 index) -> u32 {
                if (index >= meshes.size()) return kInvalidU32;
                CanonicalMesh copy = meshes[index];
                meshes.push_back(std::move(copy));
                return static_cast<u32>(meshes.size() - 1);
            });
            u32 serial = 1;
            // Mix both GUID halves in general workflows. The structured-ID
            // collision discovered here remains an active standalone case above.
            auto nextGuid = [&] {
                return Guid128::fromSeed((static_cast<u64>(seed) << 32) | serial++);
            };
            MaterialRecord base;
            base.uid = nextGuid();
            base.name = "Fixture paint";
            base.h = 210;
            base.s = 25;
            base.l = 50;
            const u32 baseMaterial = scene.addMaterial(base);

            auto description = [&](std::string name, EntityKind kind, EntityId parent,
                                    u32 meshIndex = kInvalidU32) {
                EntityCreateDesc d;
                d.guid = nextGuid();
                d.name = std::move(name);
                d.kind = kind;
                d.parent = parent;
                d.local = historyAffine(rng);
                if (meshIndex < meshes.size()) {
                    d.meshIndex = meshIndex;
                    d.localSphere = meshes[meshIndex].sphere;
                    d.materialId = baseMaterial;
                    d.colorRgba8 = base.previewRgba8();
                }
                return d;
            };
            const EntityId left = scene.createEntity(description("Left fixture", EntityKind::Group, {}));
            const EntityId right = scene.createEntity(description("Right fixture", EntityKind::Group, {}));
            scene.createEntity(description("Left sentinel", EntityKind::Mesh, left, 0));
            scene.createEntity(description("Right sentinel", EntityKind::Mesh, right, 1));
            const Guid128 leftGuid = guidOf(scene, left), rightGuid = guidOf(scene, right);
            historyEvaluate(scene, meshes, jobs);
            scene.clearHistory();
            std::vector<HistoryState> states{historyCapture(scene, meshes)};
            std::vector<std::string> labels{"baseline"};
            auto tracked = [&](std::string label, const std::function<void()>& operation) {
                const u32 beforeDepth = scene.undoDepth();
                operation();
                c.require(scene.undoDepth() == beforeDepth + 1 && scene.redoDepth() == 0,
                          context + "/" + label + ": one chronological history entry");
                historyEvaluate(scene, meshes, jobs);
                states.push_back(historyCapture(scene, meshes));
                labels.push_back(std::move(label));
            };
            auto create = [&](EntityCreateDesc d) {
                const Guid128 guid = d.guid;
                const std::string label = "Create " + d.name;
                tracked(label, [&] {
                    c.require(scene.createEntityWithUndo(d, label).isValid(),
                              context + ": create entity succeeds");
                });
                return guid;
            };
            auto id = [&](Guid128 guid) {
                const EntityId found = scene.findByGuid(guid);
                c.require(found.isValid(), context + ": stable GUID resolves live entity");
                return found;
            };

            const Guid128 assembly = create(description("Assembly", EntityKind::Group, left));
            const Guid128 meshA = create(description("Panel A", EntityKind::Mesh, id(assembly), 0));
            const Guid128 cradle = create(description("Cradle", EntityKind::Group, id(assembly)));
            const Guid128 meshB = create(description("Panel B", EntityKind::Mesh, id(cradle), 1));
            auto solidDesc = description("Parametric solid", EntityKind::ParamSolid, id(cradle));
            auto& solid = solidDesc.paramSolidDesc;
            // This fixture uses millimetres throughout (HASH scales are 1:1).
            solid.unitScale = 1;
            solid.sizeX = solid.sizeY = solid.sizeZ = solid.diameter = solid.outerDiameter = solid.height = 100;
            solid.innerDiameter = 50;
            solid.totalHeight = 200;
            solid.boltLength = 20;
            if (sequence % 2 == 0) {
                solid.shape = SplineShapeType::Cube;
                solid.sizeX = 4 + sequence * 0.125;
                solid.sizeY = 3;
                solid.sizeZ = 2;
            } else {
                solid.shape = SplineShapeType::Cylinder;
                solid.diameter = 3 + sequence * 0.125;
                solid.height = 4;
                solid.approxAngleDeg = 30;
            }
            solidDesc.materialId = baseMaterial;
            const Guid128 solidGuid = create(solidDesc);
            auto splineDesc = description("Parametric spline", EntityKind::ParamSpline, id(cradle));
            auto& spline = splineDesc.paramSplineDesc;
            spline.unitScale = 1;
            spline.side1 = spline.side2 = spline.diameter = spline.textHeight = 100;
            spline.startDiameter = spline.endDiameter = 20;
            spline.pitch = 10;
            spline.boreDiameter = 5;
            if (sequence % 2 == 0) {
                spline.shape = SplineShapeType::Square;
                spline.side1 = 2 + sequence * 0.125;
                spline.side2 = 3;
            } else {
                spline.shape = SplineShapeType::Circle;
                spline.diameter = 3 + sequence * 0.125;
                spline.approxAngleDeg = 30;
            }
            splineDesc.materialId = baseMaterial;
            const Guid128 splineGuid = create(splineDesc);

            MaterialRecord paint = base;
            paint.uid = nextGuid();
            paint.name = "Edited paint " + std::to_string(sequence);
            paint.h = 20 + sequence;
            paint.s = 70;
            paint.rough = 25;
            paint.metal = 35;
            paint.ior = 1.625;
            u32 paintedMaterial = kInvalidU32;
            tracked("Add material", [&] { paintedMaterial = scene.addMaterialWithUndo(paint); });

            std::array<unsigned, 8> editOrder{0, 1, 2, 3, 4, 5, 6, 7};
            for (std::size_t i = editOrder.size() - 1; i > 0; --i) {
                std::swap(editOrder[i], editOrder[rng.next() % (i + 1)]);
            }
            for (unsigned edit : editOrder) {
                if (edit == 0) tracked("Rename assembly", [&] {
                    c.require(scene.setNameWithUndo(id(assembly), "Assembly edited " + std::to_string(seed)),
                              context + ": rename succeeds");
                });
                if (edit == 1) tracked("Reparent panel", [&] {
                    const EntityId moving = id(meshA);
                    const Mat4d beforeWorld = worldOf(scene, moving);
                    c.require(scene.reparentEntity(moving, id(sequence % 3 ? rightGuid : leftGuid), true, true),
                              context + ": reparent succeeds");
                    scene.evaluateHierarchy(jobs);
                    c.expect(nearMatrix(worldOf(scene, moving), beforeWorld),
                             context + ": reparent preserves full Float64 affine world frame");
                });
                if (edit == 2) tracked("Transform assembly", [&] {
                    historyCommitMatrix(scene, id(assembly), historyAffine(rng), false);
                });
                if (edit == 3) tracked("Edit panel pivot", [&] {
                    const EntityId panel = id(meshB);
                    const Mat4d beforeLocal = localOf(scene, panel);
                    const Mat4d beforeWorld = worldOf(scene, panel);
                    historyCommitMatrix(scene, panel, historyAffine(rng), true);
                    scene.evaluateHierarchy(jobs);
                    c.expect(sameMatrixBits(localOf(scene, panel), beforeLocal) &&
                                 nearMatrix(worldOf(scene, panel), beforeWorld),
                             context + ": pivot editing leaves object placement unchanged");
                });
                if (edit == 4) tracked("Assign material", [&] {
                    const std::array targets{id(meshA), id(meshB), id(solidGuid), id(splineGuid)};
                    c.require(scene.setEntityMaterialWithUndo(targets, paintedMaterial),
                              context + ": batch material assignment succeeds");
                });
                if (edit == 5) tracked("Edit solid parameters", [&] {
                    const EntityId target = id(solidGuid);
                    auto p = *scene.paramSolidDesc(target);
                    if (p.shape == SplineShapeType::Cube) p.sizeZ += 0.625;
                    else p.height += 0.625;
                    scene.setParamSolidDesc(target, p, true);
                });
                if (edit == 6) tracked("Edit spline parameters", [&] {
                    const EntityId target = id(splineGuid);
                    auto p = *scene.paramSplineDesc(target);
                    if (p.shape == SplineShapeType::Square) p.side2 += 0.375;
                    else p.diameter += 0.375;
                    scene.setParamSplineDesc(target, p, true);
                });
                if (edit == 7) tracked("Edit material", [&] {
                    const MaterialRecord before = scene.materials()[paintedMaterial];
                    MaterialRecord after = before;
                    after.h += 7;
                    after.rough += 0.125;
                    after.emm = 0.25;
                    scene.updateMaterialWithUndo(paintedMaterial, before, after);
                });
            }
            tracked("Hide panel", [&] {
                c.require(scene.setVisibleWithUndo(id(meshA), false), context + ": hide succeeds");
            });
            tracked("Disable solid", [&] {
                c.require(scene.setEnabledWithUndo(id(solidGuid), false), context + ": disable succeeds");
            });
            tracked("Enable solid", [&] {
                c.require(scene.setEnabledWithUndo(id(solidGuid), true), context + ": enable succeeds");
            });
            tracked("Reorder cradle children", [&] {
                c.require(scene.reorderEntityRelativeTo(id(splineGuid), id(solidGuid), false, true),
                          context + ": authored sibling reorder succeeds");
            });
            historyRoundTrip(c, scene, meshes, jobs, states.back(), context + "/HASH before duplicate");
            std::vector<Guid128> duplicateRoots;
            tracked("Duplicate subtree", [&] {
                const std::array roots{id(assembly)};
                const auto duplicates = scene.duplicateEntities(roots, true);
                c.require(duplicates.size() == 1, context + ": duplicate returns one root");
                for (EntityId copy : duplicates) duplicateRoots.push_back(guidOf(scene, copy));
                c.expect(scene.subtreeOf(duplicates.front()).size() == scene.subtreeOf(id(assembly)).size(),
                         context + ": duplicate includes every descendant exactly once");
            });
            tracked("Delete original subtree", [&] {
                const std::array roots{id(assembly)};
                c.require(scene.deleteEntitiesWithUndo(roots, true), context + ": subtree deletion succeeds");
                c.expect(!scene.findByGuid(assembly).isValid() && !scene.findByGuid(cradle).isValid() &&
                             !scene.findByGuid(meshB).isValid() && !scene.findByGuid(solidGuid).isValid() &&
                             !scene.findByGuid(splineGuid).isValid(),
                         context + ": complete original subtree removed");
                c.expect(scene.findByGuid(meshA).isValid() &&
                             scene.findByGuid(duplicateRoots.front()).isValid(),
                         context + ": reparented panel and duplicate survive subtree deletion");
            });
            historyRoundTrip(c, scene, meshes, jobs, states.back(), context + "/HASH final edit");

            const u32 total = static_cast<u32>(states.size() - 1);
            c.require(total >= 20, context + ": sequence includes all mandatory editing steps");
            for (u32 rollback = 1; rollback <= total; ++rollback) {
                for (u32 step = 0; step < rollback; ++step) {
                    const u32 expectedStep = total - step - 1;
                    const std::string stage = context + "/undo suffix=" + std::to_string(rollback) +
                        "/state=" + std::to_string(expectedStep) + " (" + labels[expectedStep] + ")";
                    c.require(scene.undo(), stage + ": undo succeeds");
                    historyEvaluate(scene, meshes, jobs);
                    historyCompare(c, historyCapture(scene, meshes), states[expectedStep], stage);
                    c.expect(scene.undoDepth() == expectedStep && scene.redoDepth() == total - expectedStep,
                             stage + ": chronological depths match");
                }
                for (u32 step = 0; step < rollback; ++step) {
                    const u32 expectedStep = total - rollback + step + 1;
                    const std::string stage = context + "/redo suffix=" + std::to_string(rollback) +
                        "/state=" + std::to_string(expectedStep) + " (" + labels[expectedStep] + ")";
                    c.require(scene.redo(), stage + ": redo succeeds");
                    historyEvaluate(scene, meshes, jobs);
                    historyCompare(c, historyCapture(scene, meshes), states[expectedStep], stage);
                    c.expect(scene.undoDepth() == expectedStep && scene.redoDepth() == total - expectedStep,
                             stage + ": chronological depths match");
                }
            }
            const HistoryState beforeEmptyRedo = historyCapture(scene, meshes);
            c.expect(!scene.redo(), context + ": empty Redo returns false");
            historyCompare(c, historyCapture(scene, meshes), beforeEmptyRedo,
                           context + "/empty Redo is a no-op");

            const u32 branchBack = 2 + (rng.next() % (total - 2));
            for (u32 step = 0; step < branchBack; ++step) {
                c.require(scene.undo(), context + ": branch setup undo succeeds");
                historyEvaluate(scene, meshes, jobs);
                historyCompare(c, historyCapture(scene, meshes), states[total - step - 1],
                               context + "/branch setup state=" + std::to_string(total - step - 1));
            }
            const HistoryState beforeBranch = historyCapture(scene, meshes);
            const u32 branchDepth = scene.undoDepth();
            c.require(scene.setNameWithUndo(id(leftGuid), "Branched fixture " + std::to_string(seed)),
                      context + ": new branch edit succeeds");
            historyEvaluate(scene, meshes, jobs);
            const HistoryState afterBranch = historyCapture(scene, meshes);
            c.expect(scene.undoDepth() == branchDepth + 1 && scene.redoDepth() == 0,
                     context + ": new edit invalidates all stale Redo entries");
            c.expect(!scene.redo(), context + ": stale branch cannot be replayed");
            historyCompare(c, historyCapture(scene, meshes), afterBranch,
                           context + "/rejected stale Redo is a no-op");
            c.require(scene.undo(), context + ": branch undo succeeds");
            historyEvaluate(scene, meshes, jobs);
            historyCompare(c, historyCapture(scene, meshes), beforeBranch, context + "/branch undo");
            c.require(scene.redo(), context + ": branch redo succeeds");
            historyEvaluate(scene, meshes, jobs);
            historyCompare(c, historyCapture(scene, meshes), afterBranch, context + "/branch redo");
            historyRoundTrip(c, scene, meshes, jobs, afterBranch, context + "/HASH branch");
        });
    }
}
// END HISTORY WORKFLOWS

} // namespace

int main(int argc, char** argv) {
    Checks checks;
    for (int i = 1; i < argc; ++i) {
        const std::string_view option(argv[i]);
        if (option == "--list") checks.listOnly = true;
        else if (option == "--verbose-failures") checks.verboseFailures = true;
        else if (option.starts_with("--filter=")) checks.filter = option.substr(9);
        else if (option == "--help") {
            std::cout << "Usage: test_scene_workflows [--list] [--filter=substring] "
                         "[--verbose-failures]\n"
                         "Exit 0: all selected cases pass; 1: assertion failure; "
                         "2: invalid arguments or no matching cases.\n";
            return 0;
        } else {
            std::cerr << "Unknown option: " << option << '\n';
            return 2;
        }
    }
    std::cout << std::unitbuf;
    JobSystem jobs(2);
    runHierarchyWorkflows(checks, jobs);
    runGeneratorWorkflows(checks, jobs);
    runHistoryWorkflows(checks, jobs);
    return checks.finish();
}
