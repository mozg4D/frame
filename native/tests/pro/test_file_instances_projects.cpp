// Standalone C++23 contract tests linked to the real frame_test_core.
// Build/run instructions and observed defects: work/pro-w4e-file-instances.md.
// No production substitutions, expected failures, sleeps for filesystem mtimes,
// GPU, CMake registration, or persistent fixtures. Assertions survive NDEBUG.

#include "core/job_system.hpp"
#include "core/utf8_path.hpp"
#include "geometry/canonical_mesh.hpp"
#include "io/file_instance.hpp"
#include "io/gltf_io.hpp"
#include "io/hash_codec.hpp"
#include "io/mesh_io.hpp"
#include "scene/scene_store.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <optional>
#include <set>
#include <source_location>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if defined(__unix__)
#include <cerrno>
#include <csignal>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {
using namespace frame;
namespace fs = std::filesystem;

struct StopCase {};
struct Checks {
    u32 count = 0, failed = 0;
    bool expect(bool ok, std::string_view message,
                std::source_location loc = std::source_location::current()) {
        ++count;
        if (!ok) {
            ++failed;
            std::cout << "  FAIL line " << loc.line() << ": " << message << std::endl;
        }
        return ok;
    }
    void require(bool ok, std::string_view message,
                 std::source_location loc = std::source_location::current()) {
        if (!expect(ok, message, loc)) throw StopCase{};
    }
};

struct Context {
    Checks& c;
    fs::path dir;
    JobSystem jobs{2};
    Context(Checks& checks, fs::path path) : c(checks), dir(std::move(path)) {
        fs::create_directories(dir);
    }
};

struct Model {
    std::vector<CanonicalMesh> meshes;
    SceneStore scene;
    Model() { scene.setCanonicalMeshesRef(&meshes); }
    Model(const Model&) = delete;
    Model& operator=(const Model&) = delete;
};

// Independent column-major matrix/point oracle (does not call mulAffine,
// transformPoint, inverseAffine or use evaluated scene frames as expectations).
Mat4d product(const Mat4d& a, const Mat4d& b) {
    Mat4d out;
    for (int col = 0; col != 4; ++col)
        for (int row = 0; row != 4; ++row) {
            out.m[col * 4 + row] = 0;
            for (int k = 0; k != 4; ++k)
                out.m[col * 4 + row] += a.m[k * 4 + row] * b.m[col * 4 + k];
        }
    return out;
}
Mat4d shift(double x, double y = 0, double z = 0) {
    Mat4d m;
    m.m[12] = x; m.m[13] = y; m.m[14] = z;
    return m;
}
Mat4d affine(double x, double y, double z, double sx = 1, double sy = 1,
             double sz = 1, double xy = 0, double yz = 0) {
    Mat4d m = shift(x, y, z);
    m.m[0] = sx; m.m[5] = sy; m.m[10] = sz;
    m.m[4] = xy; m.m[9] = yz;
    return m;
}
bool near(double a, double b, double eps = 1e-10) {
    return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= eps;
}
bool sameMatrix(const Mat4d& a, const Mat4d& b) {
    for (int i = 0; i != 16; ++i) if (!near(a.m[i], b.m[i])) return false;
    return true;
}
std::string value(double x) {
    std::ostringstream s; s << std::setprecision(15) << x; return s.str();
}

MaterialRecord paint(std::string name, double hue) {
    MaterialRecord m;
    m.name = std::move(name); m.h = hue; m.s = 70; m.l = 45;
    m.rough = 32; m.metal = 18;
    return m;
}

CanonicalMesh shape(int version = 0, float dx = 0) {
    CanonicalMesh mesh;
    mesh.name = "Asymmetric source";
    const float s = version ? 2.0f : 1.0f;
    mesh.positions = {{dx, 0, 0}, {dx+s, 0, 0}, {dx+s, s, 0}, {dx, s, s*0.5f}};
    mesh.indices = {0, 1, 2, 0, 2, 3};
    if (version) {
        mesh.positions.push_back({dx+s, s*0.5f, s});
        mesh.indices.insert(mesh.indices.end(), {1, 4, 2});
    }
    mesh.computeSmoothNormals(); mesh.recomputeBounds();
    return mesh;
}

EntityId group(Model& m, std::string name, const Mat4d& local = {},
               EntityId parent = EntityId::invalid()) {
    EntityCreateDesc d;
    d.kind = EntityKind::Group; d.name = std::move(name); d.local = local; d.parent = parent;
    return m.scene.createEntity(d);
}
EntityId link(Model& m, std::string name, const fs::path& path,
              const Mat4d& local = {}, EntityId parent = EntityId::invalid(),
              const Mat4d& pivot = {}) {
    EntityCreateDesc d;
    d.kind = EntityKind::Instance; d.name = std::move(name);
    d.instanceParams.externalFile = pathToUtf8(path);
    d.parent = parent; d.local = local; d.pivot = pivot;
    return m.scene.createEntity(d);
}
EntityId meshEntity(Model& m, CanonicalMesh mesh, std::string name,
                    const Mat4d& local = {}, EntityId parent = EntityId::invalid(),
                    u32 material = kInvalidU32) {
    EntityCreateDesc d;
    d.kind = EntityKind::Mesh; d.name = std::move(name); d.parent = parent;
    d.local = local; d.materialId = material; d.localSphere = mesh.sphere;
    d.meshIndex = static_cast<u32>(m.meshes.size());
    m.meshes.push_back(std::move(mesh));
    return m.scene.createEntity(d);
}
EntityId part(Model& m, int version = 0, float dx = 0) {
    const u32 red = m.scene.addMaterial(paint("Copper", version ? 75 : 25));
    const u32 blue = m.scene.addMaterial(paint("Blue", version ? 260 : 200));
    CanonicalMesh mesh = shape(version, dx);
    mesh.materialPalette = {red, blue};
    mesh.triMaterialIds = version ? std::vector<u16>{1, 2, 1} : std::vector<u16>{1, 2};
    return meshEntity(m, std::move(mesh), "External part", {}, EntityId::invalid(), red);
}

std::vector<u8> bytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot read fixture: " + pathToUtf8(path));
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
void write(Context& t, const fs::path& path, std::span<const u8> data) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    t.c.require(static_cast<bool>(out), "fixture opens for writing");
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    out.close();
    t.c.require(static_cast<bool>(out), "fixture writes completely");
}
void writeText(Context& t, const fs::path& path, std::string_view text) {
    write(t, path, {reinterpret_cast<const u8*>(text.data()), text.size()});
}
std::vector<u8> hashBytes(Context& t, Model& m, bool compressed = true) {
    m.scene.evaluateHierarchy(t.jobs);
    std::vector<u8> data;
    t.c.require(hash::exportSceneToHash(m.scene, m.meshes, data, 1000, compressed), "HASH export succeeds");
    return data;
}
void save(Context& t, const fs::path& path, Model& m, bool compressed = true) {
    fs::create_directories(path.parent_path());
    m.scene.evaluateHierarchy(t.jobs);
    const std::string ext = pathToUtf8(path.extension());
    std::string err;
    bool ok = false;
    if (ext == ".hash" || ext == ".HASH") {
        const auto data = hashBytes(t, m, compressed); write(t, path, data); return;
    }
    if (ext == ".glb") ok = io::saveGlbFile(path, m.scene, m.meshes, &err);
    if (ext == ".obj") ok = io::saveObjFile(path, m.scene, m.meshes, 1000, &err);
    if (ext == ".stl") ok = io::saveStlFile(path, m.scene, m.meshes, 1000, &err);
    t.c.require(ok, "fixture export " + ext + ": " + err);
}

struct Sync {
    bool changed = false;
    std::vector<u32> meshes;
    std::vector<io::FileInstanceManager::SyncedPartInfo> parts;
    std::string status;
};
Sync sync(Context& t, Model& m, io::FileInstanceManager& manager, bool force = false) {
    Sync r;
    r.changed = manager.syncExternalInstances(m.scene, m.meshes, t.jobs, t.dir, force,
                                             r.meshes, &r.status, &r.parts);
    m.scene.evaluateHierarchy(t.jobs);
    for (u32 index : r.meshes) t.c.expect(index < m.meshes.size(), "changed mesh index is valid");
    std::set<u32> unique(r.meshes.begin(), r.meshes.end());
    t.c.expect(unique.size() == r.meshes.size(), "changed mesh indices are unique");
    return r;
}
void loaded(Context& t, const Model& m, EntityId id) {
    const auto* error = m.scene.entityError(id);
    t.c.require(!error, "FileInstance loads without entityError" + (error ? ": " + *error : ""));
    t.c.require(m.scene.meshIndices()[m.scene.toDense(id)] < m.meshes.size(), "FileInstance has a valid mesh");
    t.c.expect(!m.scene.instanceParams(id)->sourceGuid.isValid(), "file link keeps object sourceGuid empty");
}
const CanonicalMesh& linkedMesh(Context& t, const Model& m, EntityId id) {
    const u32 index = m.scene.meshIndices()[m.scene.toDense(id)];
    t.c.require(index < m.meshes.size(), "linked mesh available for oracle");
    return m.meshes[index];
}

using PointKey = std::array<i64, 3>;
using TriKey = std::array<PointKey, 3>;
struct Face {
    TriKey geometry{};
    std::optional<MaterialRecord> material;
};
using Faces = std::vector<Face>;
PointKey pointKey(const Mat4d& m, const Vec3f& p) {
    PointKey key;
    for (int i = 0; i != 3; ++i) {
        const double v = m.m[i]*p.x + m.m[4+i]*p.y + m.m[8+i]*p.z + m.m[12+i];
        if (!std::isfinite(v) || std::abs(v) > 1e8) throw std::runtime_error("non-finite/unbounded vertex");
        key[i] = std::llround(v * 100000.0); // 10 micrometres; fixtures use exact dyadic coordinates.
    }
    return key;
}
void appendFaces(Faces& out, const Model& m, const CanonicalMesh& mesh,
                 const Mat4d& world, u32 base = kInvalidU32) {
    if (mesh.indices.size() % 3) throw std::runtime_error("indices not a triangle list");
    for (size_t tri = 0; tri < mesh.indices.size()/3; ++tri) {
        Face face;
        for (int k = 0; k != 3; ++k) {
            const u32 index = mesh.indices[tri*3+static_cast<size_t>(k)];
            if (index >= mesh.positions.size()) throw std::runtime_error("out-of-range vertex index");
            face.geometry[k] = pointKey(world, mesh.positions[index]);
        }
        std::sort(face.geometry.begin(), face.geometry.end());
        u32 mat = base;
        const u16 slot = tri < mesh.triMaterialIds.size() ? mesh.triMaterialIds[tri] : 0;
        if (slot) {
            if (slot > mesh.materialPalette.size()) throw std::runtime_error("invalid triangle material slot");
            mat = mesh.materialPalette[slot-1];
        }
        if (mat != kInvalidU32) {
            if (mat >= m.scene.materials().size()) throw std::runtime_error("out-of-range material palette");
            face.material = m.scene.materials()[mat];
        }
        out.push_back(std::move(face));
    }
}
Faces authoredFaces(const Model& m, const Mat4d& world = {}) {
    Faces faces;
    for (const auto& mesh : m.meshes) appendFaces(faces, m, mesh, world);
    return faces;
}
Faces evaluatedFaces(Context& t, Model& m) {
    m.scene.evaluateHierarchy(t.jobs);
    std::vector<EvaluatedOccurrence> occurrences;
    m.scene.collectEvaluatedOccurrences(occurrences, false);
    Faces faces;
    for (const auto& o : occurrences) {
        t.c.require(o.meshIndex < m.meshes.size(), "evaluated occurrence has a valid mesh");
        appendFaces(faces, m, m.meshes[o.meshIndex], o.world, o.materialId);
    }
    return faces;
}
void compareFaces(Context& t, Faces actual, Faces expected, std::string_view stage,
                  bool materials = true, bool fullMaterial = true) {
    auto order = [](const Face& a, const Face& b) { return a.geometry < b.geometry; };
    std::sort(actual.begin(), actual.end(), order); std::sort(expected.begin(), expected.end(), order);
    const std::string label(stage);
    t.c.expect(actual.size() == expected.size(), label + ": triangle count expected=" +
               std::to_string(expected.size()) + " actual=" + std::to_string(actual.size()));
    bool geometry = actual.size() == expected.size();
    bool appearance = geometry;
    for (size_t i = 0; i < std::min(actual.size(), expected.size()); ++i) {
        geometry &= actual[i].geometry == expected[i].geometry;
        if (!materials) continue;
        const auto& want = expected[i].material;
        const auto& got = actual[i].material;
        if (!want) continue; // An unassigned source has no authored material to preserve.
        if (!got) { appearance = false; continue; }
        const auto a = got->toParamsArray(), b = want->toParamsArray();
        for (size_t k = 0; k < a.size(); ++k) {
            if (!fullMaterial && k != 0 && k != 1 && k != 2 && k != 4 && k != 5 && k != 6) continue;
            appearance &= near(a[k], b[k], fullMaterial ? 1e-8 : 2e-3);
        }
    }
    t.c.expect(geometry, label + ": transformed triangle multiset matches independent coordinates");
    if (materials) t.c.expect(appearance, label + ": every face retains expected material parameters");
}

void checkAuthoring(Context& t, const Model& m, EntityId id, const EntitySnapshot& expected,
                    std::string_view phase) {
    const auto got = m.scene.snapshotEntity(id);
    const std::string p(phase);
    t.c.expect(got.guid == expected.guid && got.kind == expected.kind, p + ": stable entity identity/kind");
    t.c.expect(got.name == expected.name, p + ": local name preserved");
    t.c.expect(got.parentGuid == expected.parentGuid, p + ": parent preserved");
    t.c.expect(sameMatrix(got.local, expected.local), p + ": local affine/shear preserved");
    t.c.expect(sameMatrix(got.pivot, expected.pivot), p + ": pivot preserved");
    t.c.expect(got.instanceParams.externalFile == expected.instanceParams.externalFile &&
               got.instanceParams.sourceGuid == expected.instanceParams.sourceGuid, p + ": link preserved");
    t.c.expect(got.flags == expected.flags, p + ": flags and selection preserved");
    t.c.expect(got.materialId == expected.materialId, p + ": local material override preserved");
}

void pathCase(Context& t, int kind) {
    const fs::path relative = kind == 3 ? pathFromUtf8("Parts with spaces/Узел №1/деталь с ё.hash") :
                              kind == 2 ? fs::path("parts/deep/part.hash") : fs::path("part.hash");
    Model source; part(source); save(t, t.dir / relative, source);
    fs::path reference = kind == 1 ? t.dir / relative : relative;
    if (kind == 2) reference = "parts/./deep/../deep/part.hash";
    Model root;
    const Mat4d placement = affine(4, 5, 6, 2, 1, -1, 0.25, 0.5);
    const auto id = link(root, "Локальная деталь", reference, placement,
                         EntityId::invalid(), shift(0.25, 0.5, 0.75));
    const auto snapshot = root.scene.snapshotEntity(id);
    io::FileInstanceManager manager; manager.setRootScenePath(t.dir / "root.hash");
    const auto r = sync(t, root, manager);
    t.c.expect(r.changed && r.meshes.size() == 1 && r.parts.size() == 1, "one file published and reported");
    loaded(t, root, id); checkAuthoring(t, root, id, snapshot, "initial sync");
    compareFaces(t, evaluatedFaces(t, root), authoredFaces(source, placement), "path resolution");
    const auto stableCount = root.meshes.size(), stableMaterials = root.scene.materials().size();
    const auto again = sync(t, root, manager);
    t.c.expect(!again.changed && again.meshes.empty() && again.parts.empty(), "unchanged file is a no-op");
    t.c.expect(root.meshes.size() == stableCount && root.scene.materials().size() == stableMaterials,
               "no-op does not allocate geometry/materials");
}

void aliases(Context& t) {
    Model source; part(source); save(t, t.dir / "parts/part.hash", source);
    Model root;
    const std::array<fs::path, 3> paths = {"parts/part.hash", "parts/../parts/./part.hash", t.dir / "parts/part.hash"};
    std::vector<EntityId> ids;
    Faces expected;
    for (size_t i = 0; i < paths.size(); ++i) {
        ids.push_back(link(root, "Alias " + std::to_string(i), paths[i], shift(static_cast<double>(i)*4)));
        auto f = authoredFaces(source, shift(static_cast<double>(i)*4));
        expected.insert(expected.end(), f.begin(), f.end());
    }
    io::FileInstanceManager manager;
    auto r = sync(t, root, manager);
    t.c.expect(r.meshes.size() == 1 && r.parts.size() == 1 && root.meshes.size() == 1,
               "canonical aliases share one loaded definition/change report");
    for (auto id : ids) {
        loaded(t, root, id);
        t.c.expect(root.scene.meshIndices()[root.scene.toDense(id)] == 0, "alias shares mesh index");
    }
    compareFaces(t, evaluatedFaces(t, root), expected, "aliases");
}

void nested(Context& t) {
    Model b; part(b);
    const Mat4d bg = affine(2, 1, -1, 1, 2, 1, 0.25);
    const auto bParent = group(b, "B parent", bg);
    const auto bMesh = b.scene.entityIds()[0];
    b.scene.reparentEntity(bMesh, bParent, false);
    const Mat4d leaf = affine(0.5, -0.5, 1, -1, 1, 1, 0, 0.25);
    b.scene.setLocalTransform(bMesh, leaf);
    const auto hidden = group(b, "Hidden descendants", shift(100));
    b.scene.setVisible(hidden, false);
    const auto hiddenMesh = meshEntity(b, shape(), "Hidden mesh", shift(500), hidden);
    b.scene.setVisible(hiddenMesh, false); // Ancestor visibility has its own independent regression below.
    save(t, t.dir / pathFromUtf8("sub/глубоко/Sub B.hash"), b);
    Model a;
    const Mat4d ag = affine(-2, 3, 0, 1, 1, 0.5, 0.5);
    const Mat4d ab = affine(1, 2, 3, 1, 1, 1, 0.25);
    const auto ap = group(a, "A parent", ag);
    link(a, "B reference", pathFromUtf8("глубоко/Sub B.hash"), ab, ap, shift(5, 6, 7));
    save(t, t.dir / "sub/Sub A.hash", a);
    Model root;
    const Mat4d rg = affine(7, -2, 4, 1.5, 1, 1, -0.25);
    const Mat4d ra = affine(-3, 1, 2, 1, -1, 1, 0, 0.5);
    const auto rp = group(root, "Root parent", rg);
    const auto id = link(root, "A reference", "sub/Sub A.hash", ra, rp, shift(8, 9));
    io::FileInstanceManager manager; manager.setRootScenePath(t.dir / "Root.hash");
    sync(t, root, manager); loaded(t, root, id);
    const Mat4d expectedWorld = product(product(product(product(product(rg, ra), ag), ab), bg), leaf);
    Faces expected; appendFaces(expected, b, b.meshes[0], expectedWorld);
    compareFaces(t, evaluatedFaces(t, root), expected, "Root -> SubA -> SubB");
    t.c.expect(root.scene.count() == 2 && root.meshes.size() == 1, "nested source nodes remain runtime-only");
    root.scene.setVisible(id, false);
    t.c.expect(evaluatedFaces(t, root).empty(), "hidden FileInstance suppresses external descendants");
    root.scene.setVisible(id, true);
    root.scene.setEnabled(id, false);
    t.c.expect(evaluatedFaces(t, root).empty(), "disabled FileInstance suppresses its geometry");
    root.scene.setEnabled(id, true);
    compareFaces(t, evaluatedFaces(t, root), expected, "visibility restored");
}

void diamond(Context& t) {
    Model leaf; part(leaf); save(t, t.dir / "shared/leaf.hash", leaf);
    for (const std::string side : {"A", "B"}) {
        Model sideModel;
        link(sideModel, "Shared", "../shared/leaf.hash", shift(side == "A" ? 2 : 6));
        save(t, t.dir / (side + "/sub.hash"), sideModel);
    }
    Model top;
    link(top, "A", "A/sub.hash"); link(top, "B", "B/sub.hash");
    save(t, t.dir / "diamond.hash", top);
    Model root; const auto id = link(root, "Diamond", "diamond.hash");
    io::FileInstanceManager manager; sync(t, root, manager); loaded(t, root, id);
    auto expected = authoredFaces(leaf, shift(2));
    auto more = authoredFaces(leaf, shift(6)); expected.insert(expected.end(), more.begin(), more.end());
    compareFaces(t, evaluatedFaces(t, root), expected, "acyclic shared dependency");
}

void cycle(Context& t, int length) {
    for (int i = 0; i < length; ++i) {
        Model file;
        const std::string next = std::string(1, static_cast<char>('A' + (i+1)%length)) + ".hash";
        link(file, "Cyclic edge", fs::path("sub/../") / next);
        // A valid mesh within the failed dependency must not be partially published.
        meshEntity(file, shape(), "Unpublished partial branch");
        save(t, t.dir / (std::string(1, static_cast<char>('A'+i)) + ".hash"), file);
    }
    fs::create_directories(t.dir / "sub");
    Model good; part(good); save(t, t.dir / "healthy.hash", good);
    Model root;
    const auto bad = link(root, "Problem node", "A.hash");
    const auto sibling = link(root, "Healthy sibling", "healthy.hash", shift(10));
    io::FileInstanceManager manager; manager.setRootScenePath(t.dir / "Root.hash");
    for (int attempt = 0; attempt < 2; ++attempt) {
        sync(t, root, manager);
        const auto* error = root.scene.entityError(bad);
        t.c.expect(error && error->find("cycle") != std::string::npos, "cycle is diagnosed on the public problem node");
        t.c.expect(root.scene.meshIndices()[root.scene.toDense(bad)] == kInvalidU32, "cyclic partial mesh never published");
        loaded(t, root, sibling);
        compareFaces(t, evaluatedFaces(t, root), authoredFaces(good, shift(10)), "healthy sibling survives cycle");
        t.c.expect(root.scene.count() == 2 && root.meshes.size() == 1, "repeated cycle attempts do not grow the scene");
    }
    save(t, t.dir / (std::string(1, static_cast<char>('A'+length-1)) + ".hash"), good);
    sync(t, root, manager); loaded(t, root, bad);
    t.c.expect(!root.scene.entityError(sibling), "repair leaves healthy sibling intact");
}

void recovery(Context& t, const std::string& ext) {
    const auto path = t.dir / ("repair." + ext);
    Model root;
    const auto parent = group(root, "Placement", affine(2, 3, 4, 1, 2, 1, 0.25));
    const auto id = link(root, "Имя & \"part\"", path.filename(), shift(1, 2), parent, shift(0.25, 0.75));
    const auto snapshot = root.scene.snapshotEntity(id);
    const auto sentinel = meshEntity(root, shape(), "Independent sibling", shift(-10));
    (void)sentinel;
    io::FileInstanceManager manager; manager.setRootScenePath(t.dir / "root.hash");
    auto failed = sync(t, root, manager);
    const auto* error = root.scene.entityError(id);
    t.c.expect(!failed.changed && error && error->find("Missing") != std::string::npos, "cold missing file produces entityError");
    t.c.expect(root.scene.meshIndices()[root.scene.toDense(id)] == kInvalidU32, "missing file publishes no mesh");
    writeText(t, path, "THIS IS NOT A VALID FRAME OR MESH FILE\n");
    failed = sync(t, root, manager);
    error = root.scene.entityError(id);
    t.c.expect(!failed.changed && error && !error->empty(), "cold corrupt file produces entityError");
    t.c.expect(evaluatedFaces(t, root).size() == 2, "unrelated sibling survives cold failures");
    checkAuthoring(t, root, id, snapshot, "cold failure");

    Model source; part(source); save(t, path, source);
    sync(t, root, manager); loaded(t, root, id);
    const auto originalBytes = bytes(path);
    const auto goodFaces = evaluatedFaces(t, root);
    const auto goodMeshCount = root.meshes.size();
    for (bool corrupt : {false, true}) {
        if (corrupt) writeText(t, path, "BROKEN\n"); else fs::remove(path);
        sync(t, root, manager);
        error = root.scene.entityError(id);
        t.c.expect(error && !error->empty(), "hot failure produces entityError");
        t.c.expect(root.meshes.size() == goodMeshCount, "hot failure does not allocate partial geometry");
        compareFaces(t, evaluatedFaces(t, root), goodFaces, "retain complete last-good publication", ext != "stl", ext == "hash");
        checkAuthoring(t, root, id, snapshot, "hot failure");
        write(t, path, originalBytes); // Identical content restoration must also clear the diagnostic.
        sync(t, root, manager); loaded(t, root, id);
        compareFaces(t, evaluatedFaces(t, root), goodFaces, "restored file", ext != "stl", ext == "hash");
    }
    t.c.expect(root.scene.undoDepth() == 0 && root.scene.redoDepth() == 0, "failure/recovery creates no Undo records");
}

void hotReload(Context& t, const std::string& ext) {
    const auto path = t.dir / ("hot." + ext);
    Model source; part(source); save(t, path, source);
    Model root;
    const Mat4d pw = affine(3, -1, 2, 1, 1.5, 1, 0.25, 0.5);
    const auto p = group(root, "Parent", pw);
    const Mat4d beforeLocal = affine(1, 2, 3, -1, 1, 1, 0.5);
    const Mat4d beforePivot = shift(0.25, 0.5, 0.75);
    const auto id = link(root, "Локальное имя & 'part'", path.filename(), beforeLocal, p, beforePivot);
    io::FileInstanceManager manager;
    sync(t, root, manager); loaded(t, root, id);
    compareFaces(t, evaluatedFaces(t, root), authoredFaces(source, product(pw, beforeLocal)),
                 "initial " + ext, ext != "stl", ext == "hash");

    const Mat4d afterLocal = affine(5, 4, -2, -2, 1, 1, 0.25);
    root.scene.setLocalTransform(id, afterLocal);
    TransformDeltaEntry move; move.items.push_back({id, beforeLocal, afterLocal});
    root.scene.commitTransformDelta(std::move(move));
    const Mat4d afterPivot = affine(0.75, -0.25, 1, 1, 1, 1, 0.25);
    TransformDeltaEntry pivot;
    TransformDeltaEntry::Item pi; pi.id = id; pi.affectsPivot = true;
    pi.beforePivot = beforePivot; pi.afterPivot = afterPivot; pivot.items.push_back(pi);
    root.scene.setLocalPivot(id, afterPivot); root.scene.commitTransformDelta(std::move(pivot));
    const auto oldName = root.scene.names()[root.scene.toDense(id)];
    t.c.require(root.scene.setNameWithUndo(id, "Pending redo name"), "name edit recorded");
    t.c.require(root.scene.undo(), "name undo leaves a real redo branch");
    root.scene.selectSingle(id);
    const auto authoring = root.scene.snapshotEntity(id);
    const auto undo = root.scene.undoDepth(), redo = root.scene.redoDepth();
    const auto historyBytes = root.scene.historyBytes();
    const auto meshCount = root.meshes.size();
    const auto meshIndex = root.scene.meshIndices()[root.scene.toDense(id)];
    const auto timestamp = fs::last_write_time(path);
    Model replacement; part(replacement, 1); save(t, path, replacement);
    fs::last_write_time(path, timestamp); // Detect content, not just timestamp or filesystem resolution.
    const auto update = sync(t, root, manager);
    t.c.expect(update.changed && update.meshes.size() == 1 && update.parts.size() == 1, "content change reported with unchanged mtime");
    if (!update.parts.empty()) t.c.expect(update.parts[0].revision == 2 && !update.parts[0].version.empty(), "part revision/version advances");
    loaded(t, root, id); checkAuthoring(t, root, id, authoring, "hot reload");
    t.c.expect(root.meshes.size() == meshCount && root.scene.meshIndices()[root.scene.toDense(id)] == meshIndex,
               "hot reload replaces the cached mesh in place");
    t.c.expect(root.scene.undoDepth() == undo && root.scene.redoDepth() == redo && root.scene.historyBytes() == historyBytes,
               "sync preserves Undo/Redo branches and byte accounting");
    const auto checkCurrent = [&](const Mat4d& local, std::string_view stage) {
        compareFaces(t, evaluatedFaces(t, root), authoredFaces(replacement, product(pw, local)), stage,
                     ext != "stl", ext == "hash");
    };
    checkCurrent(afterLocal, "updated geometry/materials");
    t.c.require(root.scene.redo(), "pending name redo works after sync");
    t.c.expect(root.scene.names()[root.scene.toDense(id)] == "Pending redo name", "redo retains name payload");
    t.c.require(root.scene.undo(), "name undo still works");
    t.c.expect(root.scene.names()[root.scene.toDense(id)] == oldName, "original local name restored");
    t.c.require(root.scene.undo(), "pivot undo works after sync");
    t.c.expect(sameMatrix(root.scene.localPivots()[root.scene.toDense(id)], beforePivot), "pivot Undo restores old pivot");
    checkCurrent(afterLocal, "pivot Undo retains current disk geometry");
    t.c.require(root.scene.undo(), "placement undo works after sync");
    t.c.expect(sameMatrix(root.scene.localTransforms()[root.scene.toDense(id)], beforeLocal), "transform Undo restores placement");
    checkCurrent(beforeLocal, "transform Undo retains current disk geometry");
    t.c.require(root.scene.redo() && root.scene.redo(), "placement and pivot Redo work");
    checkAuthoring(t, root, id, authoring, "redo");
    checkCurrent(afterLocal, "Redo retains current disk geometry");
    const auto noChange = sync(t, root, manager);
    t.c.expect(!noChange.changed && noChange.parts.empty(), "post-reload no-op reports no changes");
}

void sphereReload(Context& t, const std::string& ext) {
    const auto path = t.dir / ("translated." + ext);
    Model source; part(source); save(t, path, source);
    Model root; const auto id = link(root, "Part", path.filename());
    io::FileInstanceManager manager; sync(t, root, manager); loaded(t, root, id);
    const auto old = linkedMesh(t, root, id).sphere;
    Model replacement; part(replacement, 0, 8); save(t, path, replacement);
    sync(t, root, manager); loaded(t, root, id);
    const auto expected = linkedMesh(t, root, id).sphere;
    t.c.require(near(old.r, expected.r, 1e-6) && near(expected.x, old.x+8, 1e-6), "fixture changes centre without changing radius");
    const auto actual = root.scene.localSpheres()[root.scene.toDense(id)];
    t.c.expect(near(actual.x, expected.x, 1e-6) && near(actual.y, expected.y, 1e-6) &&
               near(actual.z, expected.z, 1e-6) && near(actual.r, expected.r, 1e-6),
               "P1 sphere centre refresh: expected x=" + value(expected.x) + " actual x=" + value(actual.x));
    compareFaces(t, evaluatedFaces(t, root), authoredFaces(replacement), "translated mesh", ext != "stl", ext == "hash");
}

void nestedReload(Context& t, bool force) {
    Model b; part(b); save(t, t.dir / "parts/deep/B.hash", b);
    Model a; link(a, "B", "deep/B.hash", shift(2)); save(t, t.dir / "parts/A.hash", a);
    const auto aBytes = bytes(t.dir / "parts/A.hash");
    Model root; const auto id = link(root, "A", "parts/A.hash", shift(3));
    io::FileInstanceManager manager; sync(t, root, manager); loaded(t, root, id);
    Model replacement; part(replacement, 1); save(t, t.dir / "parts/deep/B.hash", replacement);
    t.c.require(bytes(t.dir / "parts/A.hash") == aBytes, "only the transitive dependency changed");
    const auto r = sync(t, root, manager, force);
    t.c.expect(r.changed && !r.meshes.empty(), force ? "P1 forced sync reloads nested dependency" : "P1 ordinary sync observes nested dependency");
    compareFaces(t, evaluatedFaces(t, root), authoredFaces(replacement, shift(5)), "nested hot reload");
    // Independent cold control proves the new fixture and recursion are valid.
    Model fresh; const auto freshId = link(fresh, "A", "parts/A.hash", shift(3));
    io::FileInstanceManager freshManager; sync(t, fresh, freshManager); loaded(t, fresh, freshId);
    compareFaces(t, evaluatedFaces(t, fresh), authoredFaces(replacement, shift(5)), "fresh-manager control");
}

void forceUnchanged(Context& t) {
    Model source; part(source); save(t, t.dir / "part.hash", source);
    Model root; const auto id = link(root, "Part", "part.hash");
    io::FileInstanceManager manager; sync(t, root, manager); loaded(t, root, id);
    const auto r = sync(t, root, manager, true);
    t.c.expect(r.changed && r.meshes.size() == 1, "P1 forceReload reloads unchanged files as the public header promises");
    t.c.expect(r.parts.empty(), "forced reload of identical content reports no changed part versions");
    compareFaces(t, evaluatedFaces(t, root), authoredFaces(source), "forced identical content");
}

void timestampOnly(Context& t) {
    const auto path = t.dir / "part.hash";
    Model source; part(source); save(t, path, source);
    Model root; const auto id = link(root, "Part", path.filename());
    io::FileInstanceManager manager; sync(t, root, manager); loaded(t, root, id);
    const auto count = root.meshes.size(), mats = root.scene.materials().size();
    fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(2));
    const auto r = sync(t, root, manager);
    t.c.expect(!r.changed && r.parts.empty() && r.meshes.empty(), "mtime-only change is not a content update");
    t.c.expect(root.meshes.size() == count && root.scene.materials().size() == mats, "mtime-only change does not allocate");
    compareFaces(t, evaluatedFaces(t, root), authoredFaces(source), "mtime-only sync");
}

void companionReload(Context& t) {
    const auto path = t.dir / "part.obj";
    Model source; part(source); save(t, path, source);
    const auto objBytes = bytes(path);
    Model root; const auto id = link(root, "Part", path.filename());
    io::FileInstanceManager manager; sync(t, root, manager); loaded(t, root, id);
    const u32 material = source.meshes[0].materialPalette[0];
    auto changed = source.scene.materials()[material]; changed.h = 120; changed.rough = 65;
    source.scene.updateMaterial(material, changed); save(t, path, source);
    t.c.require(bytes(path) == objBytes, "OBJ bytes stay identical while companion MTL changes");
    const auto r = sync(t, root, manager);
    t.c.expect(r.changed && !r.meshes.empty(), "P1 OBJ companion change invalidates the linked source");
    compareFaces(t, evaluatedFaces(t, root), authoredFaces(source), "MTL-only update", true, false);
    Model fresh; const auto freshId = link(fresh, "Part", path.filename());
    io::FileInstanceManager freshManager; sync(t, fresh, freshManager); loaded(t, fresh, freshId);
    compareFaces(t, evaluatedFaces(t, fresh), authoredFaces(source), "MTL cold control", true, false);
}

void materialFields(Context& t) {
    // All fifteen material parameters not used by the current dedup predicate.
    const std::array<std::pair<size_t, double>, 15> changes = {{{3, 25}, {6, 35}, {7, 45},
        {8, 2}, {9, 3}, {10, 4}, {11, 2}, {12, 3}, {13, 25}, {14, 30},
        {15, 0.5}, {16, -1}, {17, 1.9}, {18, 50}, {19, 2}}};
    for (const auto& [field, wanted] : changes) {
        const auto path = t.dir / ("material-" + std::to_string(field) + ".hash");
        Model source; part(source); save(t, path, source);
        Model root; const auto id = link(root, "Part", path.filename());
        io::FileInstanceManager manager; sync(t, root, manager); loaded(t, root, id);
        const u32 mid = source.meshes[0].materialPalette[0];
        auto material = source.scene.materials()[mid];
        auto params = material.toParamsArray(); params[field] = wanted;
        material.applyParamsArray(params); source.scene.updateMaterial(mid, material);
        save(t, path, source);
        const auto r = sync(t, root, manager);
        t.c.require(r.changed, "material-only HASH content change triggers a load");
        const auto faces = evaluatedFaces(t, root);
        const auto face = std::find_if(faces.begin(), faces.end(), [](const Face& f) {
            return f.material && f.material->name == "Copper";
        });
        t.c.require(face != faces.end(), "material is resolved from an actual rendered triangle");
        const double actual = face->material->toParamsArray()[field];
        t.c.expect(near(actual, wanted), "P1 material field " + std::to_string(field) +
                   " reload: expected=" + value(wanted) + " actual=" + value(actual));
    }
}

void materialCollision(Context& t) {
    Model source; part(source);
    const auto first = source.scene.materials()[source.meshes[0].materialPalette[0]];
    const auto secondIndex = source.meshes[0].materialPalette[1];
    auto second = first;
    second.uid = source.scene.materials()[secondIndex].uid; second.opac = 65; second.ior = 2;
    source.scene.updateMaterial(secondIndex, second);
    save(t, t.dir / "same-label.hash", source);
    Model root; const auto id = link(root, "Part", "same-label.hash");
    io::FileInstanceManager manager; sync(t, root, manager); loaded(t, root, id);
    compareFaces(t, evaluatedFaces(t, root), authoredFaces(source), "distinct materials with same label/HSL");
}

void inheritedMaterial(Context& t, EntityKind kind) {
    Model source;
    const auto mat = source.scene.addMaterial(paint("Inherited bronze", 40));
    EntityCreateDesc d; d.kind = kind; d.name = "Source container";
    d.clonerParams.mode = ClonerMode::Linear; d.clonerParams.countX = 2;
    d.clonerParams.spacing = {4, 0, 0};
    if (kind == EntityKind::Group) d.materialId = mat;
    const auto parent = source.scene.createEntity(d);
    meshEntity(source, shape(), "Source child", shift(1), parent, kind == EntityKind::Group ? kInvalidU32 : mat);
    Faces expected;
    if (kind == EntityKind::Group) appendFaces(expected, source, source.meshes[0], shift(1), mat);
    if (kind == EntityKind::Cloner) {
        appendFaces(expected, source, source.meshes[0], {}, mat);
        appendFaces(expected, source, source.meshes[0], shift(4), mat);
    }
    if (kind == EntityKind::Symmetry) {
        appendFaces(expected, source, source.meshes[0], shift(1), mat);
        appendFaces(expected, source, source.meshes[0], product(affine(0, 0, 0, -1), shift(1)), mat);
    }
    compareFaces(t, evaluatedFaces(t, source), expected, "source appearance control");
    save(t, t.dir / "source.hash", source);
    Model root; const auto id = link(root, "External", "source.hash");
    io::FileInstanceManager manager; sync(t, root, manager); loaded(t, root, id);
    compareFaces(t, evaluatedFaces(t, root), expected, "external effective base material");
}

void allHidden(Context& t) {
    Model source; const auto parent = group(source, "Hidden parent", shift(12));
    const auto child = meshEntity(source, shape(), "Hidden child", shift(3), parent);
    source.scene.setVisible(child, false); // Isolate empty-occurrence fallback from ancestor visibility.
    source.scene.setVisible(parent, false);
    t.c.require(evaluatedFaces(t, source).empty(), "fixture has no visible geometry");
    save(t, t.dir / "hidden.hash", source);
    Model root; const auto id = link(root, "Hidden source", "hidden.hash");
    io::FileInstanceManager manager; sync(t, root, manager);
    t.c.expect(!root.scene.entityError(id), "a valid all-hidden source is not an import error");
    t.c.expect(evaluatedFaces(t, root).empty(), "P1 all-hidden external geometry stays hidden");
}

void hiddenGroup(Context& t) {
    Model source; part(source); save(t, t.dir / "part.hash", source);
    Model root; const auto parent = group(root, "Hidden group", shift(5));
    const auto id = link(root, "Visible child", "part.hash", shift(2), parent);
    io::FileInstanceManager manager; sync(t, root, manager); loaded(t, root, id);
    compareFaces(t, evaluatedFaces(t, root), authoredFaces(source, shift(7)), "visible group control");
    root.scene.setVisible(parent, false);
    t.c.expect((root.scene.flags()[root.scene.toDense(id)] & kEntityVisible) != 0,
               "hiding a Group preserves the child's authored visibility bit");
    t.c.expect(evaluatedFaces(t, root).empty(), "P1 hidden ancestor Group suppresses linked descendants");
    const auto data = hashBytes(t, root);
    hash::HashDocument doc; std::string error;
    t.c.require(hash::decodeHashBytes(data, doc, &error), "hidden-group HASH decodes");
    Model restored; hash::HashImportResult result;
    t.c.require(hash::importHashToScene(doc, restored.scene, restored.meshes, t.jobs, result), "hidden-group HASH imports");
    io::FileInstanceManager freshManager; sync(t, restored, freshManager);
    t.c.expect(evaluatedFaces(t, restored).empty(), "P1 hidden ancestor policy survives root HASH round-trip");
    root.scene.setVisible(parent, true);
    compareFaces(t, evaluatedFaces(t, root), authoredFaces(source, shift(7)), "showing group restores descendants");
}

std::vector<u8> tinyBmp(u8 red, u8 green, u8 blue) {
    // Valid uncompressed 1x1 BGR bitmap: one padded four-byte scanline.
    std::vector<u8> b(58, 0);
    b[0] = 'B'; b[1] = 'M'; b[2] = 58; b[10] = 54; b[14] = 40;
    b[18] = 1; b[22] = 1; b[26] = 1; b[28] = 24; b[34] = 4;
    b[54] = blue; b[55] = green; b[56] = red;
    return b;
}
void texturedPart(Model& source, bool alternate = false) {
    part(source);
    TextureAssetRecord asset;
    asset.uid = alternate ? Guid128::fromHexLiteral("005566778899aabbccddeeff00112233") :
                            Guid128::fromHexLiteral("00445566778899aabbccddeeff001122");
    asset.encodedBytes = alternate ? tinyBmp(20, 200, 30) : tinyBmp(200, 20, 30);
    asset.width = asset.height = 1;
    const u32 ai = source.scene.addTextureAsset(asset);
    for (const auto mid : source.meshes[0].materialPalette) {
        auto m = source.scene.materials()[mid]; m.mapAssets[kMapColor] = ai; m.mapGuids[kMapColor] = asset.uid;
        source.scene.updateMaterial(mid, m);
    }
}
void textureReload(Context& t) {
    Model source; texturedPart(source); save(t, t.dir / "texture.hash", source);
    Model root; const auto id = link(root, "Textured", "texture.hash");
    io::FileInstanceManager manager; sync(t, root, manager); loaded(t, root, id);
    Model replacement; texturedPart(replacement, true); save(t, t.dir / "texture.hash", replacement);
    const auto r = sync(t, root, manager);
    t.c.expect(r.changed, "texture-only HASH content change is observed");
    const auto faces = evaluatedFaces(t, root);
    t.c.require(!faces.empty() && faces[0].material.has_value(), "textured triangle has a material");
    const auto asset = faces[0].material->mapAssets[kMapColor];
    t.c.require(asset < root.scene.textureAssets().size(), "bound texture index is valid");
    t.c.expect(root.scene.textureAssets()[asset].encodedBytes == tinyBmp(20, 200, 30),
               "P1 texture-only reload binds the replacement texture bytes");
}
void textureRoundtrip(Context& t) {
    Model source; texturedPart(source); save(t, t.dir / "texture.hash", source);
    Model root; const auto id = link(root, "Textured", "texture.hash");
    io::FileInstanceManager manager; sync(t, root, manager); loaded(t, root, id);
    const auto data = hashBytes(t, root);
    hash::HashDocument doc; std::string error;
    t.c.require(hash::decodeHashBytes(data, doc, &error), "linked root HASH decodes: " + error);
    t.c.expect(doc.objects.size() == 1 && doc.objects[0].positions.empty() && doc.objects[0].indices.empty(),
               "saved link excludes runtime source geometry");
    bool leakedMaterial = false;
    for (const auto& m : doc.materials) leakedMaterial |= m.name == "Copper" || m.name == "Blue";
    t.c.expect(!leakedMaterial, "saved link excludes runtime source materials");
    t.c.expect(doc.assets.empty(), "P2 saved link excludes source-only runtime texture assets");
}

void containersRoundtrip(Context& t) {
    const fs::path file = pathFromUtf8("Parts/общая деталь.hash");
    Model source; part(source); save(t, t.dir / file, source);
    Model root;
    const Mat4d gw = affine(3, -2, 1, 1, 2, 1, 0.25);
    const auto g = group(root, "Assembly группа", gw);
    const Mat4d local = affine(1, 3, 2, -1, 1, 1, 0.5);
    link(root, "Group part", file, local, g, shift(0.25, 0.5));
    link(root, "Absolute link Ё & <part>", t.dir / file, shift(-7, 1), g, shift(0.5));
    EntityCreateDesc cd; cd.kind = EntityKind::Cloner; cd.name = "Cloner"; cd.parent = g;
    const Mat4d cw = cd.local = affine(-4, 0, 2, 1, 1, 2, 0.25);
    cd.clonerParams.mode = ClonerMode::Linear; cd.clonerParams.countX = 3;
    cd.clonerParams.spacing = {4, 0.5, 0};
    const auto cloner = root.scene.createEntity(cd);
    link(root, "Cloner part", file, affine(20, 10, 5, 1, 1, 1, 0.5), cloner, shift(0.25, 0.5, 0.75));
    EntityCreateDesc sd; sd.kind = EntityKind::Symmetry; sd.name = "Symmetry"; sd.parent = g;
    const Mat4d sw = sd.local = affine(0, 4, 6, 1, 0.5, 1, 0.25);
    sd.symmetryParams.axisX = true; sd.symmetryParams.axisY = false; sd.symmetryParams.axisZ = true;
    const auto symmetry = root.scene.createEntity(sd);
    const Mat4d sl = affine(2, 1, 3, 1, 1, 1, 0, 0.5);
    link(root, "Symmetry part", file, sl, symmetry, shift(4, 3, 2));
    const auto hidden = group(root, "Hidden group", shift(100), g);
    root.scene.setVisible(hidden, false);
    const auto hiddenPart = link(root, "Hidden part", file, {}, hidden);
    root.scene.setVisible(hiddenPart, false); // Separate regression covers inherited visibility.
    std::vector<EntitySnapshot> snapshots;
    for (const auto id : root.scene.entityIds()) snapshots.push_back(root.scene.snapshotEntity(id));

    Faces expected = authoredFaces(source, product(gw, local));
    const auto add = [&](const Mat4d& world) {
        auto more = authoredFaces(source, world); expected.insert(expected.end(), more.begin(), more.end());
    };
    add(product(gw, shift(-7, 1)));
    // Cloner cancels source placement about its pivot. Symmetry retains source placement/pivot policy.
    for (int i = 0; i < 3; ++i)
        add(product(product(product(gw, cw), shift(4*i, 0.5*i)), shift(-0.25, -0.5, -0.75)));
    for (int x : {1, -1}) for (int z : {1, -1})
        add(product(product(product(gw, sw), affine(0, 0, 0, x, 1, z)), sl));
    io::FileInstanceManager manager; manager.setRootScenePath(t.dir / "root.hash");
    sync(t, root, manager);
    compareFaces(t, evaluatedFaces(t, root), expected, "Group + Cloner + Symmetry");
    t.c.expect(root.scene.count() == 9 && root.meshes.size() == 1, "containers/absolute alias share one external definition");
    for (bool compressed : {false, true}) {
        const auto data = hashBytes(t, root, compressed);
        write(t, t.dir / (compressed ? "roundtrip-zip.hash" : "roundtrip-raw.hash"), data);
        hash::HashDocument doc; std::string error;
        t.c.require(hash::decodeHashBytes(data, doc, &error), "root HASH v1 decode: " + error);
        t.c.expect(doc.schemaVersion == 1 && doc.objects.size() == snapshots.size(), "HASH preserves all authored containers/links");
        bool embedded = false;
        for (const auto& o : doc.objects) embedded |= !o.positions.empty() || !o.indices.empty();
        t.c.expect(!embedded, "cached FileInstance geometry is not embedded into root HASH");
        bool runtimeMaterial = false;
        for (const auto& m : doc.materials) runtimeMaterial |= m.name == "Copper" || m.name == "Blue";
        t.c.expect(!runtimeMaterial, "root HASH does not persist runtime external materials");
        Model restored; hash::HashImportResult result;
        t.c.require(hash::importHashToScene(doc, restored.scene, restored.meshes, t.jobs, result, 0.001), "root HASH imports");
        t.c.expect(restored.scene.count() == snapshots.size() && restored.meshes.empty(), "restored root initially contains authored links only");
        for (const auto& snapshot : snapshots) {
            const auto id = restored.scene.findByGuid(snapshot.guid);
            t.c.require(id.isValid(), "stable GUID found after HASH import");
            checkAuthoring(t, restored, id, snapshot, "HASH round-trip");
            if (snapshot.kind == EntityKind::Cloner) {
                const auto* p = restored.scene.clonerParams(id);
                t.c.expect(p && p->mode == ClonerMode::Linear && p->countX == 3 &&
                           near(p->spacing.x, 4) && near(p->spacing.y, 0.5), "Cloner authoring survives HASH");
            }
            if (snapshot.kind == EntityKind::Symmetry) {
                const auto* p = restored.scene.symmetryParams(id);
                t.c.expect(p && p->axisX && !p->axisY && p->axisZ && p->keepOriginal, "Symmetry authoring survives HASH");
            }
        }
        io::FileInstanceManager restoredManager; restoredManager.setRootScenePath(t.dir / "root.hash");
        sync(t, restored, restoredManager);
        compareFaces(t, evaluatedFaces(t, restored), expected, compressed ? "compressed root reload" : "uncompressed root reload");
        const auto again = hashBytes(t, restored, compressed);
        hash::HashDocument second;
        t.c.require(hash::decodeHashBytes(again, second, &error), "second-generation HASH decodes");
        t.c.expect(second.objects.size() == doc.objects.size() && second.materials.size() == doc.materials.size() &&
                   second.assets.size() == doc.assets.size(), "repeat save/load does not accumulate runtime records");
    }
}

void projectWatch(Context& t) {
    Model source; part(source); save(t, t.dir / "part.hash", source);
    Model root; const auto id = link(root, "Part", "part.hash");
    io::FileInstanceManager manager; sync(t, root, manager); loaded(t, root, id);
    const auto rootFile = t.dir / "root.hash";
    save(t, rootFile, root);
    const auto savedBytes = bytes(rootFile);
    manager.noteRootDocumentEvent(rootFile, "saved", root.scene);
    t.c.require(!manager.isLocalDirty(root.scene) && !manager.isRootExternalDirty(), "saved root starts clean");
    const auto cursor = manager.latestWatchCursor();
    t.c.expect(manager.pollProjectChanges(root.scene, rootFile) == cursor, "unchanged watcher cursor is stable");
    const auto immediate = manager.waitForProjectChange(root.scene, rootFile, cursor, 0);
    t.c.expect(immediate.isObject() && manager.latestWatchCursor() == cursor, "zero-timeout wait is non-mutating");
    Model replacement; part(replacement, 1); save(t, t.dir / "part.hash", replacement);
    const auto changedCursor = manager.pollProjectChanges(root.scene, rootFile);
    t.c.expect(changedCursor > cursor && !manager.isRootExternalDirty(), "part update is observed independently of root disk version");
    const auto report = manager.projectChanges(root.scene, rootFile);
    const auto* change = report.findKey("lastChange");
    const auto* parts = report.findKey("parts");
    t.c.expect(parts && parts->arrayVal.size() == 1 &&
               parts->arrayVal.front().getString("hash") == root.scene.snapshotEntity(id).guid.toHex() &&
               change && change->getString("kind") == "linked", "change event identifies the persisted linked object");
    // Same sequence as the production scene.file.sync caller: runtime revisions
    // are acknowledged only if the root was clean before synchronization.
    const bool dirtyBeforeSync = manager.isLocalDirty(root.scene);
    sync(t, root, manager);
    manager.clearModifiedPartsAfterSync(root.scene, rootFile);
    if (!dirtyBeforeSync) manager.refreshLocalSavedRev(root.scene);
    t.c.expect(hashBytes(t, root) == savedBytes, "runtime refresh does not change saved root authoring bytes");
    t.c.expect(!manager.isLocalDirty(root.scene), "acknowledged runtime-only reload leaves clean root authoring clean");
    t.c.expect(manager.pollProjectChanges(root.scene, rootFile) == changedCursor, "acknowledging a part does not duplicate its event");
    t.c.require(root.scene.setNameWithUndo(id, "Unsaved local draft"), "local draft edit succeeds");
    t.c.require(manager.isLocalDirty(root.scene), "local draft is marked dirty");
    save(t, t.dir / "part.hash", source);
    const bool draftDirty = manager.isLocalDirty(root.scene);
    sync(t, root, manager);
    manager.clearModifiedPartsAfterSync(root.scene, rootFile);
    if (!draftDirty) manager.refreshLocalSavedRev(root.scene);
    t.c.expect(manager.isLocalDirty(root.scene) && root.scene.names()[root.scene.toDense(id)] == "Unsaved local draft",
               "linked refresh preserves an already-dirty local draft");
    Model otherRoot; group(otherRoot, "Changed on disk"); save(t, rootFile, otherRoot);
    t.c.expect(manager.pollProjectChanges(root.scene, rootFile) > changedCursor && manager.isRootExternalDirty(),
               "external root change produces a conflict instead of replacing the local scene");
    t.c.expect(root.scene.isAlive(id), "root watcher never replaces current authored scene implicitly");
}

void statusDiagnostic(Context& t) {
    writeText(t, t.dir / "broken.hash", "BROKEN\n");
    Model root; const auto id = link(root, "Broken", "broken.hash");
    io::FileInstanceManager manager;
    const auto r = sync(t, root, manager);
    const auto* error = root.scene.entityError(id);
    t.c.require(error && !error->empty(), "failed decode has an entityError");
    t.c.expect(r.status != "No external file changes" && !r.status.empty(),
               "P2 failure status must not be overwritten by a success/no-change message: " + r.status);
}

struct TestCase {
    std::string name;
    std::function<void(Context&)> run;
};
std::vector<TestCase> cases() {
    std::vector<TestCase> tests;
    const std::array<std::string, 4> names = {"relative", "absolute", "nested-dot-path", "utf8-spaces"};
    for (int i = 0; i < 4; ++i) tests.push_back({"paths/" + names[i], [i](Context& t) { pathCase(t, i); }});
    tests.push_back({"paths/canonical-aliases", aliases});
    tests.push_back({"nested/world-materials-visibility", nested});
    tests.push_back({"nested/acyclic-diamond", diamond});
    for (int length = 1; length <= 3; ++length)
        tests.push_back({"cycles/length-" + std::to_string(length), [length](Context& t) { cycle(t, length); }});
    for (const std::string ext : {"hash", "glb", "obj", "stl"}) {
        tests.push_back({"recovery/" + ext, [ext](Context& t) { recovery(t, ext); }});
        tests.push_back({"hot-reload/" + ext, [ext](Context& t) { hotReload(t, ext); }});
        tests.push_back({"bounds/same-radius-" + ext, [ext](Context& t) { sphereReload(t, ext); }});
    }
    tests.push_back({"nested/hot-reload", [](Context& t) { nestedReload(t, false); }});
    tests.push_back({"nested/forced-reload", [](Context& t) { nestedReload(t, true); }});
    tests.push_back({"cache/force-unchanged", forceUnchanged});
    tests.push_back({"cache/mtime-only", timestampOnly});
    tests.push_back({"dependencies/obj-mtl", companionReload});
    tests.push_back({"materials/fifteen-property-reloads", materialFields});
    tests.push_back({"materials/distinct-same-label", materialCollision});
    tests.push_back({"materials/inherited-group", [](Context& t) { inheritedMaterial(t, EntityKind::Group); }});
    tests.push_back({"materials/cloner-source", [](Context& t) { inheritedMaterial(t, EntityKind::Cloner); }});
    tests.push_back({"materials/symmetry-source", [](Context& t) { inheritedMaterial(t, EntityKind::Symmetry); }});
    tests.push_back({"visibility/all-hidden-source", allHidden});
    tests.push_back({"visibility/hidden-group-descendants", hiddenGroup});
    tests.push_back({"textures/hot-reload", textureReload});
    tests.push_back({"hash/runtime-texture-isolation", textureRoundtrip});
    tests.push_back({"hash/group-cloner-symmetry-roundtrip", containersRoundtrip});
    tests.push_back({"projects/watch-and-dirty-state", projectWatch});
    tests.push_back({"diagnostics/failure-status", statusDiagnostic});
    return tests;
}

// Parent owns every directory; even a killed/hung/crashed child leaves no fixture.
struct TempRoot {
    fs::path path;
    TempRoot() {
        const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 100; ++i) {
            path = fs::temp_directory_path() / ("frame-pro-w4e-tests-" + std::to_string(nonce) + "-" + std::to_string(i));
            if (fs::create_directory(path)) return;
        }
        throw std::runtime_error("Cannot create a unique fixture directory");
    }
    ~TempRoot() { std::error_code ec; fs::remove_all(path, ec); }
    bool cleanup() { std::error_code ec; fs::remove_all(path, ec); return !ec && !fs::exists(path); }
};

struct Result { u32 magic = 0x57453431, checks = 0, failed = 0, aborted = 0; };
Result body(const TestCase& test, const fs::path& dir) {
    Checks checks;
    bool aborted = false;
    try { Context t(checks, dir); test.run(t); }
    catch (const StopCase&) { aborted = true; }
    catch (const std::exception& e) { checks.expect(false, std::string("unexpected exception: ") + e.what()); aborted = true; }
    catch (...) { checks.expect(false, "unexpected non-standard exception"); aborted = true; }
    return {0x57453431, checks.count, checks.failed, aborted ? 1u : 0u};
}
Result isolated(const TestCase& test, const fs::path& dir, unsigned timeoutMs) {
#if defined(__unix__)
    int channel[2];
    if (::pipe(channel) != 0) throw std::runtime_error("pipe failed");
    std::cout.flush(); std::cerr.flush();
    const pid_t pid = ::fork();
    if (pid < 0) { ::close(channel[0]); ::close(channel[1]); throw std::runtime_error("fork failed"); }
    if (pid == 0) {
        ::close(channel[0]);
        const rlimit noCore{0, 0};
        if (::setrlimit(RLIMIT_CORE, &noCore) != 0) ::_exit(2);
        const Result result = body(test, dir);
        std::cout.flush(); std::cerr.flush();
        const auto n = ::write(channel[1], &result, sizeof(result));
        ::close(channel[1]);
        ::_exit(n == static_cast<ssize_t>(sizeof(result)) ? 0 : 2);
    }
    ::close(channel[1]);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    int status = 0;
    bool timedOut = false, waitFailed = false;
    for (;;) {
        const auto waited = ::waitpid(pid, &status, WNOHANG);
        if (waited == pid) break;
        if (waited < 0 && errno != EINTR) { waitFailed = true; break; }
        if (std::chrono::steady_clock::now() >= deadline) {
            timedOut = true; ::kill(pid, SIGKILL);
            while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (waitFailed) {
        ::kill(pid, SIGKILL);
        while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    }
    Result result;
    const auto n = ::read(channel[0], &result, sizeof(result)); ::close(channel[0]);
    if (timedOut || waitFailed || !WIFEXITED(status) || WEXITSTATUS(status) != 0 ||
        n != static_cast<ssize_t>(sizeof(result)) || result.magic != 0x57453431) {
        std::cout << "  FAIL process " << (timedOut ? "timeout" : "crash/runner failure") << ": " << test.name << std::endl;
        return {0x57453431, 1, 1, 1};
    }
    return result;
#else
    (void)timeoutMs;
    return body(test, dir); // Linux is the qualified platform; use an outer timeout elsewhere.
#endif
}
} // namespace

int main(int argc, char** argv) {
    try {
        std::string filter;
        bool list = false;
        unsigned timeoutMs = 10000;
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--list") list = true;
            else if (arg.starts_with("--case=")) filter = arg.substr(7);
            else if (arg.starts_with("--timeout-ms=")) {
                const std::string n = arg.substr(13);
                size_t used = 0;
                const auto parsed = std::stoul(n, &used);
                if (used != n.size() || parsed < 1 || parsed > 60000) throw std::runtime_error("timeout must be 1..60000 ms");
                timeoutMs = static_cast<unsigned>(parsed);
            } else if (arg == "--help") {
                std::cout << "Usage: test_file_instances_projects [--list] [--case=substring] [--timeout-ms=1..60000]\n";
                return 0;
            } else throw std::runtime_error("Unknown argument: " + arg);
        }
        auto tests = cases();
        std::erase_if(tests, [&](const TestCase& t) { return !filter.empty() && t.name.find(filter) == std::string::npos; });
        if (tests.empty()) throw std::runtime_error("No test case matches the filter");
        if (list) { for (const auto& test : tests) std::cout << test.name << '\n'; return 0; }
        TempRoot temporary;
        std::cout << "FileInstance/projects contracts: " << tests.size() << " cases; fixtures=" << pathToUtf8(temporary.path)
#if defined(__unix__)
                  << "; isolation=child-process; timeout-ms=" << timeoutMs
#else
                  << "; isolation=in-process (external timeout required)"
#endif
                  << std::endl;
        u32 passed = 0, failed = 0, assertions = 0, assertionFailures = 0, aborted = 0;
        const auto start = std::chrono::steady_clock::now();
        for (size_t i = 0; i < tests.size(); ++i) {
            const auto dir = temporary.path / std::to_string(i);
            std::cout << "[RUN] " << tests[i].name << std::endl;
            const Result r = isolated(tests[i], dir, timeoutMs);
            assertions += r.checks; assertionFailures += r.failed; aborted += r.aborted;
            std::error_code ec; fs::remove_all(dir, ec);
            const bool bad = r.failed != 0 || ec || fs::exists(dir);
            if (bad) ++failed; else ++passed;
            std::cout << (bad ? "[FAIL] " : "[PASS] ") << tests[i].name << " checks=" << r.checks
                      << " failures=" << r.failed << (ec ? " cleanup-error" : "") << std::endl;
        }
        const bool clean = temporary.cleanup();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count();
        std::cout << "SUMMARY {\"cases\":" << tests.size() << ",\"passed\":" << passed << ",\"failed\":" << failed
                  << ",\"assertions\":" << assertions << ",\"assertionFailures\":" << assertionFailures
                  << ",\"aborted\":" << aborted << ",\"cleanup\":" << (clean ? "true" : "false")
                  << ",\"elapsedMs\":" << ms << "}" << std::endl;
        return failed || !clean ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "Runner error: " << e.what() << '\n';
        return 2;
    }
}
