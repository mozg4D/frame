#pragma once

#include <string_view>

namespace frame {

// Only local queries and actions covered by the document's Undo journal.
// New tools must opt in. File, transport, clipboard, window, live preview,
// plugin execution and independent history effects cannot be rolled back.
inline constexpr char atomicCommands[] =
    " app.describe scene.catalogue scene.inspect scene.create scene.update scene.duplicate scene.delete "
    "scene.group scene.ungroup scene.connect scene.convert transform.set transform.apply "
    "mesh.inspect mesh.create mesh.replace mesh.edit mesh.toSplinePatch geometry.bevel "
    "spline.inspect spline.replace spline.rebuild spline.delete spline.border spline.tangents "
    "spline.outline spline.lineCut material.create material.rename material.assign material.remove "
    "material.surfaces uv.inspect uv.set uv.transform uv.unwrap "
    "animation.inspect animation.key animation.tangent animation.sampleTransforms physics.inspect "
    "curves.inspect docs.get docs.search docs.inspect view.project view.pick view.windows "
    "measure.gap belt.route stock.audit render.inspect "
    "diagnostics.frame diagnostics.appearance diagnostics.mesh diagnostics.materials "
    "diagnostics.normals diagnostics.replicas diagnostics.softSelection ";

inline bool allowsAtomicCommand(std::string_view name) {
    if (name.empty() || name.find(' ') != name.npos) return false;
    constexpr std::string_view list(atomicCommands);
    for (auto p = list.find(name); p != list.npos; p = list.find(name, p + 1)) {
        if (p && list[p - 1] == ' ' && list[p + name.size()] == ' ') return true;
    }
    return false;
}

} // namespace frame
