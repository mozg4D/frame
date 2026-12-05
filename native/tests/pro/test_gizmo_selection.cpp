// Headless behavioral contracts for editor transforms and selection.
// Build separately; intentionally retains failures against AGENTS.md.
#include "editor/transform_gizmo.hpp"
#include "editor/selection_tools.hpp"
#include "scene/viewport_camera.hpp"
#include "scene/scene_store.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numbers>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gizmo_tests {
using namespace frame;
using namespace frame::editor;
constexpr u32 kWidth = 1000;
constexpr u32 kHeight = 800;
constexpr f32 kUiScale = 1.0f;
constexpr double kPi = std::numbers::pi_v<double>;

struct SetupFailure {};
struct Suite {
    std::size_t cases = 0, passed = 0, failed = 0, checks = 0, failedChecks = 0;
    std::string current;
    std::string filter;
    bool bad = false;
    void expect(bool ok, const std::string& message, int line) {
        ++checks;
        if (ok) return;
        bad = true;
        ++failedChecks;
        std::cout << "  assertion line " << line << ": " << message << '\n';
    }
    template<class Fn> void run(const std::string& name, Fn&& fn) {
        if (!filter.empty() && name.find(filter) == std::string::npos) return;
        current = name;
        bad = false;
        ++cases;
        try { fn(); }
        catch (const SetupFailure&) {}
        catch (const std::exception& e) { expect(false, std::string("unexpected exception: ") + e.what(), 0); }
        catch (...) { expect(false, "unexpected nonstandard exception", 0); }
        if (bad) ++failed; else ++passed;
        std::cout << (bad ? "FAIL " : "PASS ") << name << '\n';
    }
};
inline Suite* activeSuite = nullptr;
inline void expect(bool ok, const std::string& message, int line) { activeSuite->expect(ok, message, line); }
inline void require(bool ok, const std::string& message, int line) {
    expect(ok, message, line);
    if (!ok) throw SetupFailure{};
}
inline void nearCheck(double actual, double expected, double tolerance, const char* text, int line) {
    std::ostringstream s;
    s << std::setprecision(17) << text << ": actual=" << actual << " expected=" << expected << " tolerance=" << tolerance;
    expect(std::isfinite(actual) && std::isfinite(expected) && std::abs(actual - expected) <= tolerance, s.str(), line);
}
#define CHECK(expr) ::gizmo_tests::expect(static_cast<bool>(expr), #expr, __LINE__)
#define CHECK_MSG(expr, message) ::gizmo_tests::expect(static_cast<bool>(expr), (message), __LINE__)
#define REQUIRE(expr) ::gizmo_tests::require(static_cast<bool>(expr), #expr, __LINE__)
#define CHECK_NEAR(actual, expected, tolerance) ::gizmo_tests::nearCheck((actual), (expected), (tolerance), #actual " ~= " #expected, __LINE__)

// Independent column-major arithmetic: expected transforms do not call production
// affine multiplication, inversion, decomposition, or gizmo delta helpers.
inline Mat4d multiply(const Mat4d& a, const Mat4d& b) {
    Mat4d out{};
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) {
        out.m[c * 4 + r] = 0;
        for (int k = 0; k < 4; ++k) out.m[c * 4 + r] += a.m[k * 4 + r] * b.m[c * 4 + k];
    }
    return out;
}
inline Mat4d translation(Vec3d v) {
    Mat4d m = Mat4d::identity(); m.m[12] = v.x; m.m[13] = v.y; m.m[14] = v.z; return m;
}
inline Mat4d scaling(Vec3d v) {
    Mat4d m = Mat4d::identity(); m.m[0] = v.x; m.m[5] = v.y; m.m[10] = v.z; return m;
}
inline Mat4d rotationZ(double angle) {
    Mat4d m = Mat4d::identity(); const double c = std::cos(angle), s = std::sin(angle);
    m.m[0] = c; m.m[1] = s; m.m[4] = -s; m.m[5] = c; return m;
}
inline double determinant3(const Mat4d& m) {
    return m.m[0]*(m.m[5]*m.m[10]-m.m[9]*m.m[6])
         - m.m[4]*(m.m[1]*m.m[10]-m.m[9]*m.m[2])
         + m.m[8]*(m.m[1]*m.m[6]-m.m[5]*m.m[2]);
}
inline bool matrixNear(const Mat4d& a, const Mat4d& b, double tolerance = 1e-8) {
    for (int i = 0; i < 16; ++i)
        if (!std::isfinite(a.m[i]) || !std::isfinite(b.m[i]) || std::abs(a.m[i]-b.m[i]) > tolerance) return false;
    return true;
}
inline bool matrixExact(const Mat4d& a, const Mat4d& b) { return std::memcmp(a.m, b.m, sizeof(a.m)) == 0; }
inline bool vecNear(Vec3d a, Vec3d b, double tolerance = 1e-8) {
    return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z)
        && std::abs(a.x-b.x)<=tolerance && std::abs(a.y-b.y)<=tolerance && std::abs(a.z-b.z)<=tolerance;
}
inline const Mat4d& localOf(const SceneStore& s, EntityId id) { return s.localTransforms()[s.toDense(id)]; }
inline const Mat4d& worldOf(const SceneStore& s, EntityId id) { return s.worldTransforms()[s.toDense(id)]; }
inline const Mat4d& pivotOf(const SceneStore& s, EntityId id) { return s.localPivots()[s.toDense(id)]; }
inline void evaluate(SceneStore& scene) { static JobSystem jobs; scene.evaluateHierarchy(jobs); }
inline ViewportCamera camera(ViewKind kind = ViewKind::Right) {
    ViewportCamera c(kind);
    if (kind == ViewKind::Perspective) c.setTargetAndAngles({0,0,0}, 0.65, 0.42, 30.0);
    else c.setOrthoCenterAndHalfHeight({0,0,0}, 10.0);
    c.updateMatrices(static_cast<f32>(kWidth) / static_cast<f32>(kHeight), {0,0,0});
    return c;
}
inline Vec2f project(const ViewportCamera& c, Vec3d p) {
    Vec2f out{}; REQUIRE(c.projectWorldToScreen(p,kWidth,kHeight,out)); return out;
}
inline EntityId addEntity(SceneStore& scene, const std::string& name = "object",
                          Mat4d local = Mat4d::identity(), EntityId parent = EntityId::invalid(),
                          Mat4d pivot = Mat4d::identity(), EntityKind kind = EntityKind::Mesh) {
    EntityCreateDesc d{}; d.name=name; d.kind=kind; d.local=local; d.parent=parent; d.pivot=pivot;
    return scene.createEntity(d);
}

// BEGIN SELECTION TESTS
namespace selection_detail {
// Analytic fixture: three parallel, four-corner XY plates at known world Z.
// Exact ray/triangle hits therefore have distances eye.z - plate.z.  No mesh
// generator, bounding-box picker, or production transform oracle is involved.
struct Plates {
    SceneStore scene;
    std::vector<CanonicalMesh> meshes;
    ViewportCamera cam = camera(ViewKind::Right);
    std::array<EntityId, 3> ids{};
    static constexpr f32 x = static_cast<f32>(kWidth) * 0.5f;
    static constexpr f32 y = static_cast<f32>(kHeight) * 0.5f;
    Plates() {
        CanonicalMesh mesh;
        mesh.positions = {{-4,-4,0}, {4,-4,0}, {4,4,0}, {-4,4,0}};
        mesh.indices = {0,1,2, 0,2,3};
        mesh.bounds.min = {-4,-4,0};
        mesh.bounds.max = {4,4,0};
        meshes.push_back(std::move(mesh));
        for (u32 i = 0; i < ids.size(); ++i) {
            EntityCreateDesc d{};
            d.name = "pick plate " + std::to_string(i);
            d.meshIndex = 0;
            d.local = translation({0,0,3.0 - 3.0 * i});
            d.localSphere = {0,0,0,6};
            // Transparent front plate must still appear only once in the cycle.
            if (i == 0) d.colorRgba8 = packRgba8(190,200,210,120);
            ids[i] = scene.createEntity(d);
        }
        evaluate(scene);
        scene.clearHistory();
    }
    EntityId click(ClickStackPicker& picker, f32 px = x, f32 py = y) {
        return picker.resolveClick(scene, meshes, cam, kWidth, kHeight, px, py, ids[0]);
    }
    void prime(ClickStackPicker& picker) {
        REQUIRE(click(picker) == ids[0]);
        REQUIRE(click(picker) == ids[1]);
    }
};
} // namespace selection_detail

void runSelectionTests(Suite& t) {
    struct ExpressionCase { const char* name; const char* input; double expected; };
    const ExpressionCase valid[] = {
        {"typed_zero", "0", 0},
        {"negative_zero", "-0", -0.0},
        {"precedence", "1 + 2 * 3", 7},
        {"parentheses", "(1 + 2) * 3", 9},
        {"left_associative_divide", "8 / 4 / 2", 1},
        {"left_associative_subtract", "8 - 3 - 2", 3},
        {"unary_signs", "-(2 + 3) * +4", -20},
        {"nested_unary", "--2 + +-3", -1},
        {"scientific_notation", "2e3 + 2.5e-2", 2000.025},
        {"decimal_comma", "1,5 + 2,25", 3.75},
        {"leading_decimal", ".5 * 4", 2},
        {"trailing_decimal", "5. / 2", 2.5},
        {"ascii_whitespace", "\t (2 + 3)\r\n / 2 ", 2.5},
        {"unicode_minus", "\u221212 + 3", -9},
        {"unicode_en_dash", "7 \u2013 2", 5},
        {"unicode_em_dash", "7 \u2014 2", 5},
        {"unicode_arabic_indic_digits", "\u0661\u0662\u0663\u0664\u0665\u0666\u0667\u0668\u0669\u0660", 1234567890},
        {"unicode_persian_digits", "\u06f1\u06f2\u06f3\u06f4\u06f5\u06f6\u06f7\u06f8\u06f9\u06f0", 1234567890},
        {"unicode_fullwidth_digits", "\uff11\uff12\uff13\uff14\uff15\uff16\uff17\uff18\uff19\uff10", 1234567890},
        {"unicode_mixed_digits", "\u2212\u0661\u0662 + \u06f3", -9},
        {"unicode_fullwidth_operators", "\uff08\uff11\uff12\uff0e\uff15\uff0b\uff12\uff09\uff0a\uff12\uff0f\uff14", 7.25},
        {"unicode_multiply_divide", "8 \u00d7 3 \u00f7 4", 6},
        {"unicode_nbsp", "1\u00a0+\u00a02", 3},
        {"unicode_fullwidth_comma", "\uff11\uff0c\uff15", 1.5},
        {"tiny_authored_scalar", "1e-310", 1e-310},
        {"tiny_finite_division", "1e-310 / 1e-310", 1},
        {"tiny_denominator_zero_numerator", "0 / 1e-310", 0},
        {"tiny_denominator_finite_result", "1e-300 / 1e-310", 1e-300 / 1e-310},
        {"large_but_finite", "1e308 / 2", 5e307},
    };
    for (const auto& c : valid) {
        t.run(std::string("parser/valid/") + c.name, [&] {
            double value = 42.125;
            const bool ok = parseFiniteExpression(c.input, value);
            CHECK_MSG(ok, std::string("finite expression must be accepted: ") + c.input);
            if (ok) {
                // Relative error only: a tiny authored scalar must not silently
                // become zero under an absolute near-zero tolerance.
                const double tolerance = std::abs(c.expected) * 8 * std::numeric_limits<double>::epsilon();
                CHECK_NEAR(value, c.expected, tolerance);
            }
        });
    }
    const std::pair<const char*, std::string> invalid[] = {
        {"empty", ""}, {"blank", " \t\r\n"},
        {"incomplete_add", "1+"}, {"incomplete_subtract", "1-"},
        {"incomplete_multiply", "2*"}, {"incomplete_divide", "3/"},
        {"incomplete_unary_minus", "-"}, {"incomplete_unary_plus", "+"},
        {"incomplete_decimal", "."}, {"incomplete_parenthesis", "("},
        {"missing_close_parenthesis", "(1+2"}, {"empty_parentheses", "()"},
        {"extra_close_parenthesis", "1+2)"},
        {"incomplete_exponent", "1e"}, {"incomplete_positive_exponent", "1e+"},
        {"incomplete_negative_exponent", "1e-"},
        {"repeated_multiply", "2**3"}, {"repeated_divide", "2//3"},
        {"implicit_multiplication", "2(3)"}, {"adjacent_literals", "1 2"},
        {"repeated_decimal", "1.2.3"}, {"repeated_comma", "1,2,3"},
        {"unsupported_function", "sin(1)"}, {"unit_suffix", "1mm"},
        {"assignment", "1=2"}, {"statement_separator", "1;2"},
        {"division_by_zero", "1/0"}, {"zero_over_zero", "0/0"},
        {"computed_zero_denominator", "1/(2-2)"},
        {"overflow_literal", "1e309"}, {"negative_overflow_literal", "-1e309"},
        {"overflow_multiply", "1e308*10"}, {"overflow_add", "1e308+1e308"},
        {"overflow_divide", "1e308/1e-2"},
        {"nan", "nan"}, {"nan_payload", "nan(123)"},
        {"infinity", "Infinity"}, {"negative_inf", "-inf"},
        {"embedded_nul", std::string("1\0+2", 4)},
        {"truncated_unicode_minus", std::string("\xe2\x88", 2)},
        {"truncated_unicode_digit", std::string("\xd9", 1)},
        {"isolated_continuation_byte", std::string("1\x80", 2)},
        {"unicode_non_digit", "\u03c0"},
    };
    for (const auto& c : invalid) {
        t.run(std::string("parser/reject/") + c.first, [&] {
            constexpr double lastValid = 42.125;
            double value = lastValid;
            CHECK(!parseFiniteExpression(c.second, value));
            CHECK_MSG(value == lastValid, "invalid input must preserve the previous authored value");
        });
    }
    t.run("parser/bounded_input_and_nesting", [&] {
        double value = 42.125;
        const std::string atLimit = std::string(255, ' ') + "1";
        CHECK(parseFiniteExpression(atLimit, value));
        CHECK(value == 1);
        value = 42.125;
        CHECK(!parseFiniteExpression(atLimit + " ", value));
        CHECK(value == 42.125);
        const std::string moderate = std::string(16, '(') + "3" + std::string(16, ')');
        CHECK(parseFiniteExpression(moderate, value));
        CHECK(value == 3);
        value = 42.125;
        const std::string excessive = std::string(80, '(') + "3" + std::string(80, ')');
        CHECK(!parseFiniteExpression(excessive, value));
        CHECK(value == 42.125);
        CHECK(!parseFiniteExpression(std::string(80, '-') + "3", value));
        CHECK(value == 42.125);
        CHECK(parseFiniteExpression("(7-1)/2", value));
        CHECK(value == 3);
    });

    using selection_detail::Plates;
    t.run("selection/ray_pick_exact_order_and_distances", [&] {
        Plates f;
        Vec3d origin{}, direction{};
        f.cam.screenToWorldRay(Plates::x, Plates::y, kWidth, kHeight, origin, direction);
        const auto hits = rayPickAllEntities(f.scene, f.meshes, origin, direction);
        REQUIRE(hits.size() == 3);
        for (u32 i = 0; i < 3; ++i) {
            CHECK(hits[i].id == f.ids[i]);
            CHECK_NEAR(hits[i].distance, origin.z - (3.0 - 3.0*i), 1e-9);
        }
        CHECK(rayPickAllEntities(f.scene, f.meshes, origin, direction, 2).size() == 2);
        CHECK(rayPickAllEntities(f.scene, f.meshes, origin, direction, 0).empty());
        const auto miss = rayPickAllEntities(f.scene, f.meshes, {9,0,origin.z}, direction);
        CHECK(miss.empty());
    });
    t.run("selection/click_stack_cycles_transparent_front_and_wraps", [&] {
        Plates f;
        ClickStackPicker p;
        for (u32 i = 0; i < 10; ++i) CHECK(f.click(p) == f.ids[i % 3]);
        CHECK(f.scene.undoDepth() == 0);
    });
    for (const auto offset : std::array<Vec2f, 4>{{{8,0},{-8,0},{0,8},{0,-8}}}) {
        t.run("selection/cycle_at_8px/" + std::to_string(offset.x) + "/" + std::to_string(offset.y), [&] {
            Plates f;
            ClickStackPicker p;
            REQUIRE(f.click(p) == f.ids[0]);
            CHECK(f.click(p, Plates::x + offset.x, Plates::y + offset.y) == f.ids[1]);
        });
    }
    for (const auto offset : std::array<Vec2f, 4>{{{8.125f,0},{-8.125f,0},{0,8.125f},{0,-8.125f}}}) {
        t.run("selection/reset_after_pointer_shift/" + std::to_string(offset.x) + "/" + std::to_string(offset.y), [&] {
            Plates f;
            ClickStackPicker p;
            f.prime(p);
            CHECK(f.click(p, Plates::x + offset.x, Plates::y + offset.y) == f.ids[0]);
            CHECK(f.click(p, Plates::x + offset.x, Plates::y + offset.y) == f.ids[1]);
        });
    }
    t.run("selection/click_tolerance_stays_anchored_to_initial_point", [&] {
        Plates f;
        ClickStackPicker p;
        REQUIRE(f.click(p) == f.ids[0]);
        REQUIRE(f.click(p, Plates::x + 8, Plates::y) == f.ids[1]);
        CHECK_MSG(f.click(p, Plates::x + 16, Plates::y) == f.ids[0],
                  "16px from the initial click must start a fresh stack (AGENTS.md:71)");
    });
    t.run("selection/click_tolerance_is_8px_distance", [&] {
        Plates f;
        ClickStackPicker p;
        f.prime(p);
        CHECK_MSG(f.click(p, Plates::x + 6, Plates::y + 6) == f.ids[0],
                  "diagonal sqrt(6^2+6^2) > 8px must restart the stack");
    });
    t.run("selection/camera_motion_restarts_stack", [&] {
        Plates f;
        ClickStackPicker p;
        f.prime(p);
        f.cam.pan(1, 0, static_cast<f32>(kHeight));
        CHECK_MSG(f.click(p) == f.ids[0], "camera motion restarts at the current front surface");
    });
    t.run("selection/camera_motion_to_background_discards_cached_hit", [&] {
        Plates f;
        ClickStackPicker p;
        f.prime(p);
        f.cam.pan(1000, 0, static_cast<f32>(kHeight));
        const EntityId miss = p.resolveClick(f.scene, f.meshes, f.cam, kWidth, kHeight,
                                             Plates::x, Plates::y, EntityId::invalid());
        CHECK_MSG(!miss.isValid(), "a background ray after camera motion cannot return an old cached owner");
    });
    t.run("selection/scene_transform_restarts_stack", [&] {
        Plates f;
        ClickStackPicker p;
        f.prime(p);
        f.scene.setLocalTransform(f.ids[2], translation({100,0,-3}));
        evaluate(f.scene);
        CHECK_MSG(f.click(p) == f.ids[0], "transforming a cached object out of the ray invalidates the stack");
    });
    t.run("selection/scene_visibility_restarts_stack", [&] {
        Plates f;
        ClickStackPicker p;
        f.prime(p);
        f.scene.setVisible(f.ids[2], false);
        CHECK_MSG(f.click(p) == f.ids[0], "a newly hidden cached owner must never be selected");
    });
    t.run("selection/scene_deletion_restarts_stack", [&] {
        Plates f;
        ClickStackPicker p;
        f.prime(p);
        f.scene.destroyEntity(f.ids[2]);
        CHECK_MSG(f.click(p) == f.ids[0], "deleting a cached owner restarts at the current front hit");
    });
    t.run("selection/document_change_restarts_stack", [&] {
        Plates f;
        ClickStackPicker p;
        f.prime(p);
        f.scene.bumpDocumentGeneration();
        CHECK_MSG(f.click(p) == f.ids[0], "document replacement invalidates the previous click stack");
    });
    t.run("selection/explicit_selection_change_restarts_stack", [&] {
        Plates f;
        ClickStackPicker p;
        f.prime(p);
        f.scene.selectSingle(f.ids[2]);
        CHECK_MSG(f.click(p) == f.ids[0], "explicit selection changes restart the click stack");
    });
    t.run("selection/explicit_reset_clears_complete_picker_cache", [&] {
        Plates f;
        ClickStackPicker p;
        f.prime(p);
        p.reset();
        CHECK(f.click(p) == f.ids[0]);
        CHECK(f.click(p) == f.ids[1]);
        p.reset();
        const EntityId miss = p.resolveClick(f.scene, f.meshes, f.cam, kWidth, kHeight,
                                             Plates::x, Plates::y, EntityId::invalid());
        CHECK(!miss.isValid());
        p.reset(); // Idempotence, including a preceding background miss.
        p.reset();
        CHECK(f.click(p) == f.ids[0]);
    });
    t.run("selection/clear_selection_removes_drawn_handles_and_refreshes_hit_state", [&] {
        Plates f;
        TransformGizmo g;
        f.scene.selectSingle(f.ids[0]);
        GizmoDrawList draw;
        g.buildDrawList(f.scene, f.cam, kWidth, kHeight, kUiScale, draw);
        REQUIRE(!draw.empty());
        const Vec2f pivotPx = project(f.cam, {0,0,3});
        REQUIRE(g.hitTest(f.scene, f.cam, kWidth, kHeight, kUiScale, pivotPx.x, pivotPx.y) != GizmoPart::None);
        f.scene.setActiveSymmetryOccurrence({f.ids[0], f.ids[0], Mat4d::identity(), true});
        f.scene.clearSelection();
        CHECK(f.scene.selectedCount() == 0);
        CHECK(!f.scene.selectedEntity().isValid());
        CHECK(!f.scene.activeSymmetryOccurrence().active);
        Vec3d pivot{};
        Mat4d basis = Mat4d::identity();
        CHECK(!g.computeFrame(f.scene, pivot, basis));
        // The owner explicitly refreshes the same draw list and hit state; a
        // standalone SceneStore has no observer relationship to this gizmo.
        g.buildDrawList(f.scene, f.cam, kWidth, kHeight, kUiScale, draw);
        CHECK(draw.empty());
        CHECK(g.hitTest(f.scene, f.cam, kWidth, kHeight, kUiScale, pivotPx.x, pivotPx.y) == GizmoPart::None);
        CHECK(g.hoveredPart() == GizmoPart::None);
        g.clearHover();
        CHECK(g.hoveredPart() == GizmoPart::None);
        CHECK(!g.hasActiveSnapTarget());
        CHECK(f.scene.undoDepth() == 0);
    });
}
// END SELECTION TESTS

// BEGIN HIT TESTS
// Every spatial part is sampled strictly inside its documented artwork, never
// found by searching hitTest's output. A proper axis-permutation basis faces the
// relevant plane toward the camera. This tests all axes even in orthographic
// views, whose ordinary world-aligned depth axis is legitimately suppressed.
struct HitSample {
    GizmoPart part;
    const char* name;
    int rightAxis;
    int upAxis;
    double rightUnits;
    double upUnits;
};
constexpr std::array<HitSample,13> kHitSamples{{
    {GizmoPart::ScaleUniform,"ScaleUniform",0,1,0.6,0.6},
    {GizmoPart::MoveX,"MoveX",0,1,4.5,0.75},
    {GizmoPart::MoveY,"MoveY",1,2,4.5,0.75},
    {GizmoPart::MoveZ,"MoveZ",2,0,4.5,0.75},
    {GizmoPart::ScaleX,"ScaleX",0,1,8.5,0.75},
    {GizmoPart::ScaleY,"ScaleY",1,2,8.5,0.75},
    {GizmoPart::ScaleZ,"ScaleZ",2,0,8.5,0.75},
    {GizmoPart::PlaneXY,"PlaneXY",0,1,3.5,3.5},
    {GizmoPart::PlaneXZ,"PlaneXZ",0,2,3.5,3.5},
    {GizmoPart::PlaneYZ,"PlaneYZ",1,2,3.5,3.5},
    {GizmoPart::RotateX,"RotateX",1,2,6.5,6.5},
    {GizmoPart::RotateY,"RotateY",2,0,6.5,6.5},
    {GizmoPart::RotateZ,"RotateZ",0,1,6.5,6.5},
}};
constexpr std::array<ViewKind,4> kHitViews{{ViewKind::Perspective,ViewKind::Top,ViewKind::Front,ViewKind::Right}};
inline Vec3d hitAxis(const Mat4d& m, int i) { return {m.m[4*i],m.m[4*i+1],m.m[4*i+2]}; }
inline void hitSetAxis(Mat4d& m, int i, Vec3d v) { m.m[4*i]=v.x; m.m[4*i+1]=v.y; m.m[4*i+2]=v.z; }
inline Mat4d hitFaceBasis(const ViewportCamera& cam, int a, int b) {
    const Vec3d r=normalize(Vec3d{cam.right().x,cam.right().y,cam.right().z});
    const Vec3d u=normalize(Vec3d{cam.up().x,cam.up().y,cam.up().z});
    const int n=3-a-b;
    Mat4d basis=Mat4d::identity();
    hitSetAxis(basis,a,r); hitSetAxis(basis,b,u);
    hitSetAxis(basis,n,cross(r,u)*(((a+1)%3==b)?1.0:-1.0));
    return basis;
}
inline Vec3d hitWorldSample(const HitSample& sample, const ViewportCamera& cam,
                            const Mat4d& basis, Vec3d pivot={}, float uiScale=1.0f) {
    const double unit=7.5*uiScale*cam.worldPerPixelAt(pivot,kHeight);
    return pivot+hitAxis(basis,sample.rightAxis)*(sample.rightUnits*unit)
                +hitAxis(basis,sample.upAxis)*(sample.upUnits*unit);
}
inline bool hitScale(GizmoPart p) { return p==GizmoPart::ScaleX || p==GizmoPart::ScaleY || p==GizmoPart::ScaleZ || p==GizmoPart::ScaleUniform; }
inline bool hitRotate(GizmoPart p) { return p==GizmoPart::RotateX || p==GizmoPart::RotateY || p==GizmoPart::RotateZ; }
inline bool hitColoredVertex(const GizmoDrawList& list, Vec2f p, u32 rgb) {
    for (const auto& tri:list.tris) if ((tri.colorRgba8&0x00ffffffu)==rgb) {
        for (const auto& v:std::array<Vec2f,3>{tri.a,tri.b,tri.c})
            if (std::hypot(v.x-p.x,v.y-p.y)<0.002f) return true;
    }
    return false;
}

void runHitTests(Suite& t) {
    for (ViewKind kind:kHitViews) for (const auto& sample:kHitSamples) {
        t.run(std::string("hit/")+viewKindLabel(kind)+"/"+sample.name,[&] {
            auto cam=camera(kind);
            const Mat4d basis=hitFaceBasis(cam,sample.rightAxis,sample.upAxis);
            CHECK_NEAR(determinant3(basis),1.0,2e-7);
            for (float uiScale:std::array<float,2>{1.0f,1.75f}) {
                TransformGizmo g;
                const Vec2f p=project(cam,hitWorldSample(sample,cam,basis,{},uiScale));
                const auto hit=g.hitTestFrame({},basis,true,true,cam,kWidth,kHeight,uiScale,p.x,p.y);
                CHECK_MSG(hit==sample.part,std::string("interior sample must hit ")+sample.name+", got enum "+std::to_string(static_cast<int>(hit)));
                CHECK(g.hoveredPart()==sample.part);
                GizmoDrawList draw;
                g.buildDrawListFrame({},basis,true,true,cam,kWidth,kHeight,uiScale,draw);
                CHECK(!draw.tris.empty());
                if (hitScale(sample.part)) {
                    CHECK(g.hitTestFrame({},basis,false,true,cam,kWidth,kHeight,uiScale,p.x,p.y)==GizmoPart::None);
                }
                if (hitRotate(sample.part)) {
                    CHECK(g.hitTestFrame({},basis,true,false,cam,kWidth,kHeight,uiScale,p.x,p.y)==GizmoPart::None);
                }
                g.clearHover(); CHECK(g.hoveredPart()==GizmoPart::None);
                CHECK(g.hitTestFrame({},basis,true,true,cam,kWidth,kHeight,uiScale,5,5)==GizmoPart::None);
            }
        });
    }

    for (ViewKind kind:std::array<ViewKind,3>{ViewKind::Top,ViewKind::Front,ViewKind::Right}) {
        t.run(std::string("hit/canonical-axis-directions/")+viewKindLabel(kind),[&] {
            const auto cam=camera(kind);
            const Vec3d r=kind==ViewKind::Front?Vec3d{0,0,1}:Vec3d{1,0,0};
            const Vec3d u=kind==ViewKind::Top?Vec3d{0,0,1}:Vec3d{0,1,0};
            const Vec3d f=kind==ViewKind::Top?Vec3d{0,-1,0}:(kind==ViewKind::Front?Vec3d{1,0,0}:Vec3d{0,0,-1});
            CHECK(vecNear({cam.right().x,cam.right().y,cam.right().z},r));
            CHECK(vecNear({cam.up().x,cam.up().y,cam.up().z},u));
            CHECK(vecNear({cam.forward().x,cam.forward().y,cam.forward().z},f));
            const auto p=project(cam,r*2.0+u*3.0);
            CHECK_NEAR(p.x,580.0,1e-5); CHECK_NEAR(p.y,280.0,1e-5);
            Vec3d rayO{},rayD{}; cam.screenToWorldRay(p.x,p.y,kWidth,kHeight,rayO,rayD);
            CHECK(vecNear(rayD,f));
            const Vec3d q=rayO+rayD*dot(r*2.0+u*3.0-rayO,rayD);
            CHECK(vecNear(q,r*2.0+u*3.0,1e-7));
            TransformGizmo g;
            const GizmoPart expectedRight=kind==ViewKind::Front?GizmoPart::MoveZ:GizmoPart::MoveX;
            const GizmoPart expectedUp=kind==ViewKind::Top?GizmoPart::MoveZ:GizmoPart::MoveY;
            CHECK(g.hitTestFrame({},Mat4d::identity(),true,true,cam,kWidth,kHeight,1,533.75f,394.375f)==expectedRight);
            CHECK(g.hitTestFrame({},Mat4d::identity(),true,true,cam,kWidth,kHeight,1,505.625f,366.25f)==expectedUp);
            const GizmoPart plane=kind==ViewKind::Top?GizmoPart::PlaneXZ:(kind==ViewKind::Front?GizmoPart::PlaneYZ:GizmoPart::PlaneXY);
            const GizmoPart arc=kind==ViewKind::Top?GizmoPart::RotateY:(kind==ViewKind::Front?GizmoPart::RotateX:GizmoPart::RotateZ);
            CHECK(g.hitTestFrame({},Mat4d::identity(),true,true,cam,kWidth,kHeight,1,526.25f,373.75f)==plane);
            CHECK(g.hitTestFrame({},Mat4d::identity(),true,true,cam,kWidth,kHeight,1,548.75f,351.25f)==arc);
        });
    }
    t.run("hit/perspective-parity-and-screen-controls",[&] {
        auto cam=camera(ViewKind::Perspective);
        cam.setTargetAndAngles({0,0,0},0,0,30);
        const auto px=project(cam,{1,0,0}),py=project(cam,{0,1,0});
        CHECK(px.x<500); CHECK(py.y<400); // World-Z-reflected Frame Perspective.
        for (Vec3d wp:std::array<Vec3d,3>{{{1,2,0},{-3,1,2},{2,-1,-4}}}) {
            const auto p=project(cam,wp); Vec3d ro{},rd{};
            cam.screenToWorldRay(p.x,p.y,kWidth,kHeight,ro,rd);
            CHECK(length(cross(wp-ro,rd))<2e-6);
        }
        TransformGizmo g;
        CHECK(g.hitTestFrame({},Mat4d::identity(),true,true,cam,kWidth,kHeight,1,500,310)==GizmoPart::MoveScreen);
        CHECK(g.hitTestFrame({},Mat4d::identity(),true,true,cam,kWidth,kHeight,1,592.25f,400)==GizmoPart::RotateScreen);
        CHECK(g.hitTestFrame({},Mat4d::identity(),true,false,cam,kWidth,kHeight,1,592.25f,400)==GizmoPart::None);
        for (ViewKind kind:std::array<ViewKind,3>{ViewKind::Top,ViewKind::Front,ViewKind::Right}) {
            const auto ortho=camera(kind);
            CHECK(g.hitTestFrame({},Mat4d::identity(),true,true,ortho,kWidth,kHeight,1,500,310)==GizmoPart::None);
            CHECK(g.hitTestFrame({},Mat4d::identity(),true,true,ortho,kWidth,kHeight,1,592.25f,400)==GizmoPart::None);
        }
    });

    t.run("hit/shared-arc-scale-boundary-painter-order",[&] {
        const auto cam=camera(); TransformGizmo g;
        // This is a shared artwork edge, where the documented triangle painter
        // order applies. Priority over nearby spline/vertex controls is a
        // separate routing contract and does not reorder gizmo triangles.
        CHECK(g.hitTestFrame({},Mat4d::identity(),true,true,cam,kWidth,kHeight,1,563.75f,385)==GizmoPart::RotateZ);
    });

    for (bool cancel:std::array<bool,2>{false,true}) {
        t.run(std::string("hit/reflections-frozen-and-reset/")+(cancel?"cancel":"complete"),[&] {
            SceneStore scene; const auto id=addEntity(scene); scene.selectSingle(id); evaluate(scene);
            auto cam=camera(ViewKind::Perspective); TransformGizmo g;
            REQUIRE(g.beginDrag(scene,cam,kWidth,kHeight,1,500,310));
            REQUIRE(g.activePart()==GizmoPart::MoveScreen);
            cam.setTargetAndAngles({0,0,0},-0.65,0.42,30);
            const double unit=7.5*cam.worldPerPixelAt({},kHeight);
            const Vec2f plus=project(cam,{10*unit,0,0}),minus=project(cam,{-10*unit,0,0});
            const u32 scaleXRgb=packRgba8(255,170,170,0)&0x00ffffffu;
            GizmoDrawList draw;
            g.buildDrawList(scene,cam,kWidth,kHeight,1,draw);
            CHECK(hitColoredVertex(draw,plus,scaleXRgb));
            CHECK(!hitColoredVertex(draw,minus,scaleXRgb));
            CHECK(g.hitTest(scene,cam,kWidth,kHeight,1,20,20)==GizmoPart::MoveScreen);
            if (cancel) g.cancelDrag(scene); else { CommandBus bus; g.endDrag(scene,bus); }
            CHECK(!g.isDragging()); CHECK(g.activePart()==GizmoPart::None); CHECK(!g.hasActiveSnapTarget());
            CHECK(scene.undoDepth()==0);
            g.buildDrawList(scene,cam,kWidth,kHeight,1,draw);
            CHECK(hitColoredVertex(draw,minus,scaleXRgb));
            CHECK(!hitColoredVertex(draw,plus,scaleXRgb));
            // A second gesture must take the new reflected side as its start.
            REQUIRE(g.beginDrag(scene,cam,kWidth,kHeight,1,500,310));
            cam.setTargetAndAngles({0,0,0},0.65,0.42,30);
            g.buildDrawList(scene,cam,kWidth,kHeight,1,draw);
            CHECK(hitColoredVertex(draw,project(cam,{-10*unit,0,0}),scaleXRgb));
            CHECK(!hitColoredVertex(draw,project(cam,{10*unit,0,0}),scaleXRgb));
            g.cancelDrag(scene);
            g.buildDrawList(scene,cam,kWidth,kHeight,1,draw);
            CHECK(hitColoredVertex(draw,project(cam,{10*unit,0,0}),scaleXRgb));
        });
    }

    t.run("modifiers/pivot-key-tap-hold-and-repeat",[&] {
        TransformGizmo g;
        CHECK(!g.pivotEdit()); g.onPivotKeyUp(0); CHECK(!g.pivotEdit());
        g.onPivotKeyDown(1); CHECK(g.pivotEdit()); g.onPivotKeyDown(1.05); CHECK(g.pivotEdit());
        g.onPivotKeyUp(1.10); CHECK(g.pivotEdit());
        g.onPivotKeyDown(2); CHECK(!g.pivotEdit()); g.onPivotKeyUp(2.10); CHECK(!g.pivotEdit());
        g.onPivotKeyDown(3); CHECK(g.pivotEdit()); g.onPivotKeyUp(3.25); CHECK(!g.pivotEdit());
        g.setPivotEdit(true); g.onPivotKeyDown(4); CHECK(!g.pivotEdit());
        g.onPivotKeyUp(4.50); CHECK(g.pivotEdit());
        g.onPivotKeyUp(5); CHECK(g.pivotEdit());
        g.togglePivotEdit(); CHECK(!g.pivotEdit());
    });
    for (const auto& sample:kHitSamples) if (hitScale(sample.part)) {
        t.run(std::string("modifiers/pivot-edit-disables/")+sample.name,[&] {
            const auto cam=camera(); const auto basis=hitFaceBasis(cam,sample.rightAxis,sample.upAxis);
            SceneStore scene; const auto id=addEntity(scene,"pivot",basis); scene.selectSingle(id); evaluate(scene);
            TransformGizmo g; g.setPivotEdit(true);
            const auto p=project(cam,hitWorldSample(sample,cam,basis));
            CHECK(g.hitTest(scene,cam,kWidth,kHeight,1,p.x,p.y)==GizmoPart::None);
            CHECK(!g.beginDrag(scene,cam,kWidth,kHeight,1,p.x,p.y));
            CHECK(!g.isDragging()); CHECK(matrixExact(localOf(scene,id),basis)); CHECK(scene.undoDepth()==0);
        });
    }
    t.run("modifiers/quantize-snap-mutual-exclusion",[&] {
        TransformGizmo g; CHECK(!g.quantizeEnabled()); CHECK(!g.snapEnabled());
        g.setQuantizeEnabled(true); CHECK(g.quantizeEnabled()); CHECK(!g.snapEnabled());
        g.setSnapEnabled(true); CHECK(!g.quantizeEnabled()); CHECK(g.snapEnabled());
        g.setQuantizeEnabled(false); CHECK(g.snapEnabled());
        g.toggleQuantize(); CHECK(g.quantizeEnabled()); CHECK(!g.snapEnabled());
        g.toggleSnap(); CHECK(!g.quantizeEnabled()); CHECK(g.snapEnabled());
        g.toggleSnap(); CHECK(!g.quantizeEnabled()); CHECK(!g.snapEnabled());
        g.toggleQuantize(); g.setSnapEnabled(false); CHECK(g.quantizeEnabled()); CHECK(!g.snapEnabled());
    });
    t.run("modifiers/radial-rotation-step-boundaries-and-ui-scale",[&] {
        for (float uiScale:std::array<float,3>{0.5f,1.0f,2.0f}) {
            CHECK_NEAR(TransformGizmo::computeRadialRotateStepDeg(0,uiScale),10,0);
            CHECK_NEAR(TransformGizmo::computeRadialRotateStepDeg(94.99f*uiScale,uiScale),10,0);
            CHECK_NEAR(TransformGizmo::computeRadialRotateStepDeg(95*uiScale,uiScale),5,0);
            CHECK_NEAR(TransformGizmo::computeRadialRotateStepDeg(179.99f*uiScale,uiScale),5,0);
            CHECK_NEAR(TransformGizmo::computeRadialRotateStepDeg(180*uiScale,uiScale),1,0);
            CHECK_NEAR(TransformGizmo::computeRadialRotateStepDeg(500*uiScale,uiScale),1,0);
        }
    });
    for (const auto& [radius,expectedDeg]:std::array<std::pair<double,double>,3>{{{60,20},{120,15},{220,17}}}) {
        t.run("modifiers/radial-rotation-gesture/"+std::to_string(static_cast<int>(radius)),[&] {
            SceneStore scene; const auto id=addEntity(scene); scene.selectSingle(id); evaluate(scene);
            const auto cam=camera(); TransformGizmo g; g.setQuantizeEnabled(true);
            REQUIRE(g.beginDrag(scene,cam,kWidth,kHeight,1,548.75f,351.25f));
            REQUIRE(g.activePart()==GizmoPart::RotateZ);
            const double angle=62*kPi/180; // 45 degree press + an authored 17 degree drag.
            g.updateDrag(scene,cam,kWidth,kHeight,static_cast<float>(500+radius*std::cos(angle)),static_cast<float>(400-radius*std::sin(angle)));
            CHECK(matrixNear(localOf(scene,id),rotationZ(expectedDeg*kPi/180),2e-7));
            g.cancelDrag(scene); CHECK(matrixExact(localOf(scene,id),Mat4d::identity())); CHECK(scene.undoDepth()==0);
        });
    }

    for (ViewKind kind:kHitViews) for (const auto& sample:kHitSamples) {
        const bool axis=sample.part==GizmoPart::MoveX || sample.part==GizmoPart::MoveY || sample.part==GizmoPart::MoveZ;
        const bool plane=sample.part==GizmoPart::PlaneXY || sample.part==GizmoPart::PlaneXZ || sample.part==GizmoPart::PlaneYZ;
        if (!axis && !plane) continue;
        t.run(std::string("snap/constraints/")+viewKindLabel(kind)+"/"+sample.name,[&] {
            const auto cam=camera(kind); const Mat4d basis=hitFaceBasis(cam,sample.rightAxis,sample.upAxis);
            SceneStore scene; const auto id=addEntity(scene,"moving",basis);
            const Vec3d r=hitAxis(basis,sample.rightAxis),u=hitAxis(basis,sample.upAxis);
            const Vec3d depth=cross(r,u);
            const Vec3d target=r*2.35+u*1.25+depth*0.8;
            EntityCreateDesc d{}; d.kind=EntityKind::Spline; d.name="stationary snap target";
            d.splineData.cage.vertices.resize(1); d.splineData.cage.vertices[0].pos=target;
            scene.createEntity(d); scene.selectSingle(id); evaluate(scene);
            TransformGizmo g; g.setCoordSpace(CoordSpace::Object); g.setSnapEnabled(true);
            const auto start=project(cam,hitWorldSample(sample,cam,basis));
            REQUIRE(g.beginDrag(scene,cam,kWidth,kHeight,1,start.x,start.y));
            REQUIRE(g.activePart()==sample.part);
            const auto end=project(cam,target);
            g.updateDrag(scene,cam,kWidth,kHeight,end.x,end.y,true); // Temporary Q must not override S.
            const Vec3d expected=axis?r*2.35:r*2.35+u*1.25;
            CHECK(vecNear(localOf(scene,id).translationVec(),expected,2e-7));
            CHECK(g.hasActiveSnapTarget()); CHECK(vecNear(g.activeSnapWorld(),expected,2e-7));
            CHECK_NEAR(dot(localOf(scene,id).translationVec(),depth),0,2e-7);
            g.cancelDrag(scene); CHECK(matrixExact(localOf(scene,id),basis)); CHECK(!g.hasActiveSnapTarget());
        });
    }
    t.run("snap/measures-projected-move-target-not-strip-pointer",[&] {
        SceneStore scene; const auto id=addEntity(scene); scene.selectSingle(id);
        EntityCreateDesc d{}; d.kind=EntityKind::Spline; d.name="on-axis stationary vertex";
        d.splineData.cage.vertices.resize(1); d.splineData.cage.vertices[0].pos={2.37,0,0}; scene.createEntity(d);
        evaluate(scene); const auto cam=camera(); TransformGizmo g; g.setSnapEnabled(true);
        const Vec2f start{533.75f,394.375f}; REQUIRE(g.beginDrag(scene,cam,kWidth,kHeight,1,start.x,start.y));
        REQUIRE(g.activePart()==GizmoPart::MoveX);
        g.updateDrag(scene,cam,kWidth,kHeight,start.x+2.37f/0.025f,start.y);
        // Predicted moving pivot is exactly on the stationary vertex. The
        // pointer itself retains the 34 px offset of the clicked strip.
        CHECK_NEAR(localOf(scene,id).translationVec().x,2.37,2e-6);
        CHECK(vecNear(g.activeSnapWorld(),{2.37,0,0},2e-6));
        g.cancelDrag(scene);
    });
    t.run("quantize/move-is-relative-to-non-grid-start",[&] {
        SceneStore scene; const Vec3d origin{0.35,0.45,0.25};
        const auto id=addEntity(scene,"offset",translation(origin)); scene.selectSingle(id); evaluate(scene);
        const auto cam=camera(); TransformGizmo g; g.setQuantizeEnabled(true);
        const auto center=project(cam,origin); const Vec2f start{center.x+33.75f,center.y-5.625f};
        REQUIRE(g.beginDrag(scene,cam,kWidth,kHeight,1,start.x,start.y)); REQUIRE(g.activePart()==GizmoPart::MoveX);
        g.updateDrag(scene,cam,kWidth,kHeight,start.x+1.24f/0.025f,start.y);
        CHECK(vecNear(localOf(scene,id).translationVec(),{1.35,0.45,0.25},2e-7));
        g.cancelDrag(scene);
    });
    for (bool useSnap:std::array<bool,2>{false,true}) {
        t.run(std::string(useSnap?"snap":"quantize")+"/oblique-object-plane-retains-constraint",[&] {
            const double a=8*kPi/180,cs=std::cos(a),sn=std::sin(a);
            Mat4d basis=Mat4d::identity(); basis.m[5]=cs; basis.m[6]=sn; basis.m[9]=-sn; basis.m[10]=cs;
            const Vec3d normal{0,-sn,cs},planeY{0,cs,sn};
            SceneStore scene; const auto id=addEntity(scene,"tilted plane",basis); scene.selectSingle(id); evaluate(scene);
            const auto cam=camera(); TransformGizmo g; g.setCoordSpace(CoordSpace::Object);
            if (useSnap) g.setSnapEnabled(true); else g.setQuantizeEnabled(true);
            const Vec3d press=Vec3d{3.5,0,0}*0.1875+planeY*(3.5*0.1875);
            const auto start=project(cam,press),end=project(cam,press+Vec3d{0.6,0,0}+planeY*0.7);
            REQUIRE(g.beginDrag(scene,cam,kWidth,kHeight,1,start.x,start.y)); REQUIRE(g.activePart()==GizmoPart::PlaneXY);
            g.updateDrag(scene,cam,kWidth,kHeight,end.x,end.y);
            const Vec3d delta=localOf(scene,id).translationVec(); CHECK(length(delta)>0.1);
            CHECK_NEAR(dot(delta,normal),0,1e-7);
            g.cancelDrag(scene); CHECK(matrixExact(localOf(scene,id),basis));
        });
    }
}
// END HIT TESTS

// BEGIN COMPONENT TESTS
// Analytic fixtures use a planar two-triangle square and authored Bezier spans.
// Their expected coordinates/counts are independent of mesh/spline edit kernels.
CanonicalMesh componentQuad() {
    CanonicalMesh m;
    m.positions = {{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0}};
    m.indices = {0,1,2,0,2,3};
    return m;
}
bool componentMeshExact(const CanonicalMesh& a, const CanonicalMesh& b) {
    return a.indices == b.indices && a.positions.size() == b.positions.size()
        && (a.positions.empty() || std::memcmp(a.positions.data(),b.positions.data(),a.positions.size()*sizeof(Vec3f)) == 0);
}
Vec3d componentPosition(const CanonicalMesh& mesh, std::size_t index) {
    const auto& p = mesh.positions[index]; return {p.x,p.y,p.z};
}
Vec2f componentPress(const ViewportCamera& cam, Vec3d pivot, GizmoPart part) {
    Vec2f p = project(cam,pivot);
    // Right view identity frame: one artwork unit = 7.5 screen pixels.
    if (part == GizmoPart::MoveX) { p.x += 37.5f; p.y -= 7.5f; }
    if (part == GizmoPart::MoveY) { p.x += 7.5f; p.y -= 37.5f; }
    if (part == GizmoPart::ScaleX) { p.x += 63.75f; p.y -= 7.5f; }
    if (part == GizmoPart::ScaleUniform) { p.x += 5.0f; p.y -= 5.0f; }
    if (part == GizmoPart::RotateZ) { p.x += 48.75f; p.y -= 48.75f; }
    return p;
}
EntityId componentOwner(SceneStore& scene, Mat4d local = Mat4d::identity()) {
    const auto id = addEntity(scene,"component owner",local);
    scene.selectSingle(id); evaluate(scene); scene.clearHistory(); return id;
}
SplineNodeData componentSplineData() {
    SplineNodeData d;
    d.cage.vertices.resize(3);
    d.cage.vertices[0].pos = {0,0,0};
    d.cage.vertices[1].pos = {4,0,0};
    d.cage.vertices[2].pos = {8,0,0};
    d.cage.segments.resize(2);
    d.cage.segments[0].a=0; d.cage.segments[0].b=1;
    d.cage.segments[0].ha={1,1,0}; d.cage.segments[0].hb={-1,1,0};
    d.cage.segments[1].a=1; d.cage.segments[1].b=2;
    d.cage.segments[1].ha={1,0.5,0}; d.cage.segments[1].hb={-1,0.5,0};
    return d;
}
EntityId componentSplineOwner(SceneStore& scene, const SplineNodeData& data) {
    EntityCreateDesc d{}; d.name="spline owner"; d.kind=EntityKind::Spline; d.splineData=data;
    auto id=scene.createEntity(d); scene.selectSingle(id); evaluate(scene); scene.clearHistory(); return id;
}
bool componentSplineExact(const SplineNodeData& a, const SplineNodeData& b) {
    if (a.cage.vertices.size()!=b.cage.vertices.size() || a.cage.segments.size()!=b.cage.segments.size()
        || a.isSurfacePatch!=b.isSurfacePatch
        || a.patchMode!=b.patchMode || a.subdiv!=b.subdiv || a.autoLod!=b.autoLod
        || a.runtimeLodScale!=b.runtimeLodScale) return false;
    for (std::size_t i=0;i<a.cage.vertices.size();++i)
        if (std::memcmp(&a.cage.vertices[i].pos,&b.cage.vertices[i].pos,sizeof(Vec3d))!=0) return false;
    for (std::size_t i=0;i<a.cage.segments.size();++i) {
        const auto& x=a.cage.segments[i]; const auto& y=b.cage.segments[i];
        if (x.a!=y.a || x.b!=y.b || std::memcmp(&x.ha,&y.ha,sizeof(Vec3d))!=0
            || std::memcmp(&x.hb,&y.hb,sizeof(Vec3d))!=0) return false;
    }
    return true;
}
void componentCheckIdle(const TransformGizmo& gizmo) {
    CHECK(!gizmo.isDragging()); CHECK(!gizmo.isComponentDragging()); CHECK(!gizmo.isSplineDragging());
    CHECK(gizmo.activePart()==GizmoPart::None); CHECK(!gizmo.hasActiveSnapTarget());
}

void runComponentTests(Suite& t) {
    t.run("component/polygon lone vertex Move changes selected logical vertex only",[]{
        SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera();
        auto mesh=componentQuad(); const auto before=mesh; auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
        mesh_edit::ComponentSelection sel; sel.vertices={0}; TransformGizmo g;
        const auto p=componentPress(cam,{-1,-1,0},GizmoPart::MoveX);
        REQUIRE(g.beginComponentDrag(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Vertex,cam,kWidth,kHeight,1,p.x,p.y));
        CHECK(g.activePart()==GizmoPart::MoveX);
        REQUIRE(g.updateComponentDrag(scene,mesh,topo,cam,kWidth,kHeight,p.x+20,p.y));
        CHECK(vecNear(componentPosition(mesh,0),{-0.5,-1,0},2e-6));
        for (u32 i=1;i<4;++i) CHECK(vecNear(componentPosition(mesh,i),componentPosition(before,i),0));
        CanonicalMesh undoMesh; u32 welded=kInvalidU32;
        CHECK(g.endComponentDrag(mesh,sel,mesh_edit::EditMode::Vertex,undoMesh,&welded));
        CHECK(welded==kInvalidU32); CHECK(componentMeshExact(undoMesh,before));
        // This low-level API hands the caller an exact Undo snapshot, rather than committing SceneStore history.
        CHECK(scene.undoDepth()==0); componentCheckIdle(g);
    });
    for (auto part : {GizmoPart::ScaleX,GizmoPart::ScaleUniform,GizmoPart::RotateZ}) {
        t.run("component/polygon lone hard vertex rejects part "+std::to_string(static_cast<int>(part)),[=]{
            SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera();
            auto mesh=componentQuad(); auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
            mesh_edit::ComponentSelection sel; sel.vertices={0}; TransformGizmo g;
            const auto p=componentPress(cam,{-1,-1,0},part);
            CHECK(!g.beginComponentDrag(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Vertex,cam,kWidth,kHeight,1,p.x,p.y));
            componentCheckIdle(g);
        });
    }
    t.run("component/polygon lone hard vertex allows rotation in Pivot Edit",[]{
        SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera();
        auto mesh=componentQuad(); const auto before=mesh; auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
        mesh_edit::ComponentSelection sel; sel.vertices={0}; TransformGizmo g; g.setPivotEdit(true);
        const auto p=componentPress(cam,{-1,-1,0},GizmoPart::RotateZ);
        const bool begun=g.beginComponentDrag(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Vertex,cam,kWidth,kHeight,1,p.x,p.y);
        CHECK_MSG(begun,"AGENTS: lone hard polygon vertex permits Rotate in Pivot Edit");
        if (begun) { CHECK(g.activePart()==GizmoPart::RotateZ); g.cancelComponentDrag(mesh); }
        CHECK(componentMeshExact(mesh,before)); CHECK(scene.undoDepth()==0);
    });
    t.run("component/polygon Pivot Edit disables group Scale",[]{
        SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera();
        auto mesh=componentQuad(); auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
        mesh_edit::ComponentSelection sel; sel.vertices={0,1}; TransformGizmo g; g.setPivotEdit(true);
        const auto p=componentPress(cam,{0,-1,0},GizmoPart::ScaleX);
        const bool begun=g.beginComponentDrag(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Vertex,cam,kWidth,kHeight,1,p.x,p.y);
        CHECK_MSG(!begun,"AGENTS: no Scale in Pivot Edit, including component gestures");
        if (begun) g.cancelComponentDrag(mesh);
    });
    t.run("component/polygon Pivot Edit Move leaves geometry and world frame fixed",[]{
        SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera();
        auto mesh=componentQuad(); const auto before=mesh; auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
        const auto authored=localOf(scene,owner); mesh_edit::ComponentSelection sel; sel.vertices={0,1};
        TransformGizmo g; g.setPivotEdit(true); const auto p=componentPress(cam,{0,-1,0},GizmoPart::MoveX);
        REQUIRE(g.beginComponentDrag(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Vertex,cam,kWidth,kHeight,1,p.x,p.y));
        g.updateComponentDrag(scene,mesh,topo,cam,kWidth,kHeight,p.x+20,p.y);
        CHECK_MSG(componentMeshExact(mesh,before),"Pivot Edit must move a temporary component pivot without changing vertices");
        CHECK(matrixExact(localOf(scene,owner),authored)); g.cancelComponentDrag(mesh);
        CHECK(componentMeshExact(mesh,before)); CHECK(scene.undoDepth()==0);
    });
    for (bool sendSamePosition : {false,true}) {
        t.run(std::string("component/polygon zero motion ")+(sendSamePosition?"with update":"press release"),[=]{
            SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera(); auto mesh=componentQuad();
            const auto before=mesh; auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
            mesh_edit::ComponentSelection sel; sel.vertices={0}; TransformGizmo g;
            const auto p=componentPress(cam,{-1,-1,0},GizmoPart::MoveX);
            REQUIRE(g.beginComponentDrag(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Vertex,cam,kWidth,kHeight,1,p.x,p.y));
            if (sendSamePosition) CHECK(!g.updateComponentDrag(scene,mesh,topo,cam,kWidth,kHeight,p.x,p.y));
            CanonicalMesh out; CHECK(!g.endComponentDrag(mesh,sel,mesh_edit::EditMode::Vertex,out));
            CHECK(componentMeshExact(mesh,before)); CHECK(scene.undoDepth()==0); componentCheckIdle(g);
        });
    }
    t.run("component/polygon cancel restores exact coordinates indices and ignores late motion",[]{
        SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera(); auto mesh=componentQuad();
        const auto before=mesh; auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
        mesh_edit::ComponentSelection sel; sel.vertices={0,1}; TransformGizmo g;
        const auto p=componentPress(cam,{0,-1,0},GizmoPart::MoveX);
        REQUIRE(g.beginComponentDrag(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Vertex,cam,kWidth,kHeight,1,p.x,p.y));
        REQUIRE(g.updateComponentDrag(scene,mesh,topo,cam,kWidth,kHeight,p.x+29,p.y));
        g.cancelComponentDrag(mesh); CHECK(componentMeshExact(mesh,before));
        CHECK(!g.updateComponentDrag(scene,mesh,topo,cam,kWidth,kHeight,p.x+100,p.y));
        CHECK(componentMeshExact(mesh,before)); CHECK(scene.undoDepth()==0); componentCheckIdle(g);
    });
    t.run("component/polygon Move conjugates world delta through sheared owner",[]{
        SceneStore scene; Mat4d authored=scaling({2,3,1}); authored.m[4]=0.5;
        const auto owner=componentOwner(scene,authored); auto cam=camera(); auto mesh=componentQuad();
        const auto before=mesh; auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
        mesh_edit::ComponentSelection sel; sel.vertices={0}; TransformGizmo g;
        const auto p=componentPress(cam,{-2.5,-3,0},GizmoPart::MoveY);
        REQUIRE(g.beginComponentDrag(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Vertex,cam,kWidth,kHeight,1,p.x,p.y));
        REQUIRE(g.updateComponentDrag(scene,mesh,topo,cam,kWidth,kHeight,p.x,p.y-40));
        // World (0,1,0) -> local (-1/12,1/3,0) through inverse([[2,.5],[0,3]]).
        CHECK(vecNear(componentPosition(mesh,0),{-1.0-1.0/12.0,-1.0+1.0/3.0,0},2e-6));
        for (u32 i=1;i<4;++i) CHECK(vecNear(componentPosition(mesh,i),componentPosition(before,i),0));
        CHECK(matrixExact(localOf(scene,owner),authored)); g.cancelComponentDrag(mesh);
        CHECK(componentMeshExact(mesh,before));
    });
    t.run("component/polygon completed single Move welds to stationary vertex and removes degenerate face",[]{
        SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera(); auto mesh=componentQuad();
        const auto before=mesh; auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
        mesh_edit::ComponentSelection sel; sel.vertices={0}; TransformGizmo g;
        const auto p=componentPress(cam,{-1,-1,0},GizmoPart::MoveX);
        REQUIRE(g.beginComponentDrag(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Vertex,cam,kWidth,kHeight,1,p.x,p.y));
        REQUIRE(g.updateComponentDrag(scene,mesh,topo,cam,kWidth,kHeight,p.x+80,p.y));
        CanonicalMesh out; u32 welded=kInvalidU32;
        REQUIRE(g.endComponentDrag(mesh,sel,mesh_edit::EditMode::Vertex,out,&welded));
        CHECK(welded!=kInvalidU32); CHECK(mesh.indices.size()==3); CHECK(mesh.positions.size()==3);
        CHECK(componentMeshExact(out,before)); REQUIRE(sel.vertices.size()==1);
        CHECK(sel.vertices[0]==welded);
        bool destinationPresent=false;
        for (std::size_t i=0;i<mesh.positions.size();++i) {
            destinationPresent |= vecNear(componentPosition(mesh,i),{1,-1,0},0);
            CHECK(!vecNear(componentPosition(mesh,i),{0,-1,0},1e-8));
        }
        CHECK_MSG(destinationPresent,"Weld keeps the stationary destination, never the midpoint");
    });
    t.run("component/polygon cancellation never auto-welds coincident moved vertex",[]{
        SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera(); auto mesh=componentQuad();
        const auto before=mesh; auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
        mesh_edit::ComponentSelection sel; sel.vertices={0}; TransformGizmo g;
        const auto p=componentPress(cam,{-1,-1,0},GizmoPart::MoveX);
        REQUIRE(g.beginComponentDrag(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Vertex,cam,kWidth,kHeight,1,p.x,p.y));
        g.updateComponentDrag(scene,mesh,topo,cam,kWidth,kHeight,p.x+80,p.y); g.cancelComponentDrag(mesh);
        CHECK(componentMeshExact(mesh,before)); CHECK(scene.undoDepth()==0);
    });
    t.run("component/polygon multiple selected vertices never auto-weld",[]{
        SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera(); auto mesh=componentQuad();
        auto topo=mesh_edit::LogicalMeshTopology::build(mesh); mesh_edit::ComponentSelection sel; sel.vertices={0,3};
        TransformGizmo g; const auto p=componentPress(cam,{-1,0,0},GizmoPart::MoveX);
        REQUIRE(g.beginComponentDrag(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Vertex,cam,kWidth,kHeight,1,p.x,p.y));
        g.updateComponentDrag(scene,mesh,topo,cam,kWidth,kHeight,p.x+80,p.y);
        CanonicalMesh out; u32 welded=0;
        CHECK(g.endComponentDrag(mesh,sel,mesh_edit::EditMode::Vertex,out,&welded));
        CHECK(welded==kInvalidU32); CHECK(mesh.indices.size()==6);
    });
    for (int modifier=1;modifier<=3;++modifier) {
        t.run("component/polygon lone vertex modifiers remain plain Move "+std::to_string(modifier),[=]{
            SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera(); auto mesh=componentQuad();
            const auto before=mesh; auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
            mesh_edit::ComponentSelection sel; sel.vertices={0}; TransformGizmo g;
            const auto p=componentPress(cam,{-1,-1,0},GizmoPart::MoveX);
            REQUIRE(g.beginComponentDragEx(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Vertex,cam,kWidth,kHeight,1,p.x,p.y,false,0.5f,(modifier&1)!=0,(modifier&2)!=0));
            CHECK(mesh.indices==before.indices); CHECK(mesh.positions.size()==before.positions.size());
            g.updateComponentDrag(scene,mesh,topo,cam,kWidth,kHeight,p.x+20,p.y);
            CHECK(vecNear(componentPosition(mesh,0),{-0.5,-1,0},2e-6));
            g.cancelComponentDrag(mesh); CHECK(componentMeshExact(mesh,before));
        });
    }
    for (int modifier=1;modifier<=3;++modifier) {
        t.run("component/polygon complete faces copy or perimeter extrusion "+std::to_string(modifier),[=]{
            SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera(); auto mesh=componentQuad();
            // A horizontal XZ square permits an observable +Y extrusion in Right view.
            mesh.positions={{-1,0,-1},{1,0,-1},{1,0,1},{-1,0,1}};
            const auto before=mesh; auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
            mesh_edit::ComponentSelection sel; sel.faces={0,1}; TransformGizmo g;
            const auto p=componentPress(cam,{0,0,0},GizmoPart::MoveY);
            REQUIRE(g.beginComponentDragEx(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Polygon,cam,kWidth,kHeight,1,p.x,p.y,false,0.5f,(modifier&1)!=0,(modifier&2)!=0));
            // Ctrl wins: 2 existing+2 copied triangles. Shift: 2 cap+8 perimeter-wall triangles.
            CHECK(mesh.indices.size()==((modifier&1)?12u:30u)); CHECK(sel.faces.size()==2);
            g.updateComponentDrag(scene,mesh,topo,cam,kWidth,kHeight,p.x,p.y-40);
            if (modifier&1) {
                // Identify originals by unselected triangles, independent of vertex-slot reordering.
                for (u32 face=0;face<mesh.indices.size()/3;++face) {
                    const bool copied=std::find(sel.faces.begin(),sel.faces.end(),face)!=sel.faces.end();
                    for (u32 corner=0;corner<3;++corner)
                        CHECK_NEAR(mesh.positions[mesh.indices[face*3+corner]].y,copied?1.0:0.0,2e-6);
                }
            }
            CanonicalMesh out; CHECK(g.endComponentDrag(mesh,sel,mesh_edit::EditMode::Polygon,out));
            CHECK(componentMeshExact(out,before)); CHECK(scene.undoDepth()==0); componentCheckIdle(g);
        });
        t.run("component/polygon modified topology cancel restores authored mesh "+std::to_string(modifier),[=]{
            SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera(); auto mesh=componentQuad();
            const auto before=mesh; auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
            mesh_edit::ComponentSelection sel; sel.faces={0,1}; TransformGizmo g;
            const auto p=componentPress(cam,{0,0,0},GizmoPart::MoveX);
            REQUIRE(g.beginComponentDragEx(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Polygon,cam,kWidth,kHeight,1,p.x,p.y,false,0.5f,(modifier&1)!=0,(modifier&2)!=0));
            g.updateComponentDrag(scene,mesh,topo,cam,kWidth,kHeight,p.x+17,p.y);
            g.cancelComponentDrag(mesh); CHECK(componentMeshExact(mesh,before)); CHECK(scene.undoDepth()==0);
            componentCheckIdle(g);
        });
        t.run("component/polygon modifier zero motion creates no edit "+std::to_string(modifier),[=]{
            SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera(); auto mesh=componentQuad();
            const auto before=mesh; auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
            mesh_edit::ComponentSelection sel; sel.faces={0,1}; TransformGizmo g;
            const auto p=componentPress(cam,{0,0,0},GizmoPart::MoveX);
            REQUIRE(g.beginComponentDragEx(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Polygon,cam,kWidth,kHeight,1,p.x,p.y,false,0.5f,(modifier&1)!=0,(modifier&2)!=0));
            CanonicalMesh out;
            CHECK_MSG(!g.endComponentDrag(mesh,sel,mesh_edit::EditMode::Polygon,out),"A zero-motion modified press/release must not hand the caller an Undo edit");
            CHECK_MSG(componentMeshExact(mesh,before),"A zero-motion click must not retain temporary copied/extruded topology");
            CHECK(scene.undoDepth()==0);
        });
    }
    for (int modifier=1;modifier<=3;++modifier) {
        t.run("component/polygon edge Ctrl Shift extrudes one quad "+std::to_string(modifier),[=]{
            SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera(); auto mesh=componentQuad();
            const auto before=mesh; auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
            mesh_edit::ComponentSelection sel; sel.edges={{0,1}}; TransformGizmo g;
            const auto p=componentPress(cam,{0,-1,0},GizmoPart::MoveY);
            REQUIRE(g.beginComponentDragEx(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Edge,cam,kWidth,kHeight,1,p.x,p.y,false,0.5f,(modifier&1)!=0,(modifier&2)!=0));
            CHECK(mesh.indices.size()==12); CHECK(sel.edges.size()==1);
            g.updateComponentDrag(scene,mesh,topo,cam,kWidth,kHeight,p.x,p.y+40);
            g.cancelComponentDrag(mesh); CHECK(componentMeshExact(mesh,before)); CHECK(scene.undoDepth()==0);
        });
    }
    for (auto part : {GizmoPart::RotateZ,GizmoPart::ScaleUniform}) {
        t.run("component/spline tangent bearing lone vertex transforms handles only "+std::to_string(static_cast<int>(part)),[=]{
            SceneStore scene; const auto data=componentSplineData(); const auto owner=componentSplineOwner(scene,data); auto cam=camera();
            spline_edit::SplineSelection sel; sel.vertices={0}; TransformGizmo g;
            const auto p=componentPress(cam,{0,0,0},part);
            REQUIRE(g.beginSplineDrag(scene,owner,sel,cam,kWidth,kHeight,1,p.x,p.y));
            CHECK(g.activePart()==part); Vec2f target=p; Vec3d expectedHandle{};
            if (part==GizmoPart::ScaleUniform) { target.x+=40; expectedHandle={1.2,1.2,0}; }
            else {
                const auto center=project(cam,{0,0,0}); const double radius=std::hypot(p.x-center.x,p.y-center.y);
                target={static_cast<f32>(center.x+radius*std::cos(75*kPi/180)),static_cast<f32>(center.y-radius*std::sin(75*kPi/180))};
                expectedHandle={std::cos(kPi/6)-std::sin(kPi/6),std::sin(kPi/6)+std::cos(kPi/6),0};
            }
            REQUIRE(g.updateSplineDrag(scene,sel,cam,kWidth,kHeight,target.x,target.y));
            const auto* after=scene.splineData(owner); REQUIRE(after);
            for (u32 i=0;i<3;++i) CHECK(vecNear(after->cage.vertices[i].pos,data.cage.vertices[i].pos,1e-8));
            CHECK(vecNear(after->cage.segments[0].ha,expectedHandle,2e-6));
            CHECK(vecNear(after->cage.segments[0].hb,data.cage.segments[0].hb,0));
            g.cancelSplineDrag(scene); CHECK(componentSplineExact(*scene.splineData(owner),data));
            CHECK(scene.undoDepth()==0); componentCheckIdle(g);
        });
    }
    for (bool sendSamePosition : {false,true}) {
        t.run(std::string("component/spline zero motion ")+(sendSamePosition?"with update":"press release"),[=]{
            SceneStore scene; const auto data=componentSplineData(); const auto owner=componentSplineOwner(scene,data); auto cam=camera();
            spline_edit::SplineSelection sel; sel.vertices={0}; TransformGizmo g; const auto p=componentPress(cam,{0,0,0},GizmoPart::MoveX);
            REQUIRE(g.beginSplineDrag(scene,owner,sel,cam,kWidth,kHeight,1,p.x,p.y));
            if (sendSamePosition) CHECK(!g.updateSplineDrag(scene,sel,cam,kWidth,kHeight,p.x,p.y));
            CHECK(!g.endSplineDrag(scene,sel)); CHECK(componentSplineExact(*scene.splineData(owner),data));
            CHECK(scene.undoDepth()==0); componentCheckIdle(g);
        });
    }
    t.run("component/spline Move cancel exact data and late update ignored",[]{
        SceneStore scene; const auto data=componentSplineData(); const auto owner=componentSplineOwner(scene,data); auto cam=camera();
        spline_edit::SplineSelection sel; sel.vertices={0}; TransformGizmo g; const auto p=componentPress(cam,{0,0,0},GizmoPart::MoveX);
        REQUIRE(g.beginSplineDrag(scene,owner,sel,cam,kWidth,kHeight,1,p.x,p.y));
        g.updateSplineDrag(scene,sel,cam,kWidth,kHeight,p.x+34,p.y); g.cancelSplineDrag(scene);
        CHECK(componentSplineExact(*scene.splineData(owner),data)); CHECK(scene.undoDepth()==0);
        CHECK(!g.updateSplineDrag(scene,sel,cam,kWidth,kHeight,p.x+80,p.y));
        CHECK(componentSplineExact(*scene.splineData(owner),data)); componentCheckIdle(g);
    });
    t.run("component/spline Move commits exactly one Undo and exact Redo",[]{
        SceneStore scene; const auto data=componentSplineData(); const auto owner=componentSplineOwner(scene,data); auto cam=camera();
        spline_edit::SplineSelection sel; sel.vertices={0}; TransformGizmo g; const auto p=componentPress(cam,{0,0,0},GizmoPart::MoveY);
        REQUIRE(g.beginSplineDrag(scene,owner,sel,cam,kWidth,kHeight,1,p.x,p.y));
        g.updateSplineDrag(scene,sel,cam,kWidth,kHeight,p.x,p.y-20);
        g.updateSplineDrag(scene,sel,cam,kWidth,kHeight,p.x,p.y-40);
        CHECK(g.endSplineDrag(scene,sel)); CHECK(scene.undoDepth()==1);
        const auto after=*scene.splineData(owner); CHECK(vecNear(after.cage.vertices[0].pos,{0,1,0},1e-8));
        REQUIRE(scene.undo()); CHECK(componentSplineExact(*scene.splineData(owner),data)); CHECK(scene.undoDepth()==0);
        REQUIRE(scene.redo()); CHECK(componentSplineExact(*scene.splineData(owner),after)); CHECK(scene.undoDepth()==1);
        CHECK(!g.endSplineDrag(scene,sel)); CHECK(scene.undoDepth()==1);
    });
    t.run("component/spline Ctrl vertex group copies only complete selected segments and one Undo",[]{
        SceneStore scene; const auto data=componentSplineData(); const auto owner=componentSplineOwner(scene,data); auto cam=camera();
        spline_edit::SplineSelection sel; sel.vertices={0,1}; TransformGizmo g; const auto p=componentPress(cam,{2,0,0},GizmoPart::MoveY);
        REQUIRE(g.beginSplineDragEx(scene,owner,sel,cam,kWidth,kHeight,1,p.x,p.y,true,false));
        auto* current=scene.splineData(owner); REQUIRE(current);
        CHECK(current->cage.vertices.size()==5); CHECK(current->cage.segments.size()==3);
        CHECK(sel.vertices.size()==2);
        g.updateSplineDrag(scene,sel,cam,kWidth,kHeight,p.x,p.y-40);
        current=scene.splineData(owner);
        for (u32 i=0;i<3;++i) CHECK(vecNear(current->cage.vertices[i].pos,data.cage.vertices[i].pos,0));
        for (u32 v:sel.vertices) { REQUIRE(v<current->cage.vertices.size()); CHECK_NEAR(current->cage.vertices[v].pos.y,1,1e-8); }
        CHECK(g.endSplineDrag(scene,sel)); CHECK(scene.undoDepth()==1); const auto after=*scene.splineData(owner);
        REQUIRE(scene.undo()); CHECK(componentSplineExact(*scene.splineData(owner),data));
        REQUIRE(scene.redo()); CHECK(componentSplineExact(*scene.splineData(owner),after));
    });
    for (int modifier=1;modifier<=3;++modifier) {
        t.run("component/spline edge Ctrl Shift extrudes quad cycle and cancellation "+std::to_string(modifier),[=]{
            SceneStore scene; const auto data=componentSplineData(); const auto owner=componentSplineOwner(scene,data); auto cam=camera();
            spline_edit::SplineSelection sel; sel.segments={0}; TransformGizmo g; const auto p=componentPress(cam,{2,0,0},GizmoPart::MoveY);
            REQUIRE(g.beginSplineDragEx(scene,owner,sel,cam,kWidth,kHeight,1,p.x,p.y,(modifier&1)!=0,(modifier&2)!=0));
            const auto* after=scene.splineData(owner); REQUIRE(after);
            CHECK(after->cage.vertices.size()==5); CHECK(after->cage.segments.size()==5);
            REQUIRE(sel.segments.size()==1); CHECK(sel.segments[0]!=0);
            g.updateSplineDrag(scene,sel,cam,kWidth,kHeight,p.x,p.y-40);
            g.cancelSplineDrag(scene); CHECK(componentSplineExact(*scene.splineData(owner),data));
            CHECK(scene.undoDepth()==0); componentCheckIdle(g);
        });
        t.run("component/spline edge modifiers zero motion creates zero Undo "+std::to_string(modifier),[=]{
            SceneStore scene; const auto data=componentSplineData(); const auto owner=componentSplineOwner(scene,data); auto cam=camera();
            spline_edit::SplineSelection sel; sel.segments={0}; TransformGizmo g; const auto p=componentPress(cam,{2,0,0},GizmoPart::MoveY);
            REQUIRE(g.beginSplineDragEx(scene,owner,sel,cam,kWidth,kHeight,1,p.x,p.y,(modifier&1)!=0,(modifier&2)!=0));
            CHECK_MSG(!g.endSplineDrag(scene,sel),"Press/release without pointer motion must not commit spline extrusion");
            CHECK(scene.undoDepth()==0); CHECK(componentSplineExact(*scene.splineData(owner),data));
        });
    }
    t.run("component/spline Ctrl vertex copy cancellation restores exact authored topology",[]{
        SceneStore scene; const auto data=componentSplineData(); const auto owner=componentSplineOwner(scene,data); auto cam=camera();
        spline_edit::SplineSelection sel; sel.vertices={0,1}; TransformGizmo g; const auto p=componentPress(cam,{2,0,0},GizmoPart::MoveY);
        REQUIRE(g.beginSplineDragEx(scene,owner,sel,cam,kWidth,kHeight,1,p.x,p.y,true,true));
        g.updateSplineDrag(scene,sel,cam,kWidth,kHeight,p.x,p.y-23); g.cancelSplineDrag(scene);
        CHECK(componentSplineExact(*scene.splineData(owner),data)); CHECK(scene.undoDepth()==0); componentCheckIdle(g);
    });
    t.run("component/spline Ctrl vertex copy zero motion creates zero Undo",[]{
        SceneStore scene; const auto data=componentSplineData(); const auto owner=componentSplineOwner(scene,data); auto cam=camera();
        spline_edit::SplineSelection sel; sel.vertices={0,1}; TransformGizmo g; const auto p=componentPress(cam,{2,0,0},GizmoPart::MoveY);
        REQUIRE(g.beginSplineDragEx(scene,owner,sel,cam,kWidth,kHeight,1,p.x,p.y,true,false));
        CHECK_MSG(!g.endSplineDrag(scene,sel),"Press/release without pointer motion must not commit spline duplication");
        CHECK(scene.undoDepth()==0); CHECK(componentSplineExact(*scene.splineData(owner),data));
    });
    t.run("component/spline completed single Move weld retains stationary destination span and exact Undo",[]{
        SceneStore scene; auto data=componentSplineData();
        data.cage.segments[0].ha={0,0,0}; data.cage.segments[0].hb={0,0,0};
        const auto owner=componentSplineOwner(scene,data); auto cam=camera();
        spline_edit::SplineSelection sel; sel.vertices={0}; TransformGizmo g; const auto p=componentPress(cam,{0,0,0},GizmoPart::MoveX);
        REQUIRE(g.beginSplineDrag(scene,owner,sel,cam,kWidth,kHeight,1,p.x,p.y));
        REQUIRE(g.updateSplineDrag(scene,sel,cam,kWidth,kHeight,p.x+160,p.y));
        u32 welded=kInvalidU32; REQUIRE(g.endSplineDrag(scene,sel,&welded));
        CHECK(welded!=kInvalidU32); const auto* after=scene.splineData(owner); REQUIRE(after);
        CHECK(after->cage.vertices.size()==2); REQUIRE(after->cage.segments.size()==1);
        REQUIRE(sel.vertices.size()==1); REQUIRE(sel.vertices[0]<after->cage.vertices.size());
        CHECK(sel.vertices[0]==welded); CHECK(vecNear(after->cage.vertices[sel.vertices[0]].pos,{4,0,0},0));
        CHECK(vecNear(after->cage.segments[0].ha,data.cage.segments[1].ha,0));
        CHECK(vecNear(after->cage.segments[0].hb,data.cage.segments[1].hb,0));
        CHECK(scene.undoDepth()==1); REQUIRE(scene.undo()); CHECK(componentSplineExact(*scene.splineData(owner),data));
    });
    t.run("component/spline rotation must not auto-weld coincident independent endpoint",[]{
        SceneStore scene; auto data=componentSplineData();
        data.cage.vertices.resize(4); data.cage.vertices[2].pos={0,0,0}; data.cage.vertices[3].pos={0,4,0};
        data.cage.segments[1].a=2; data.cage.segments[1].b=3;
        const auto owner=componentSplineOwner(scene,data); auto cam=camera();
        spline_edit::SplineSelection sel; sel.vertices={0}; TransformGizmo g; const auto p=componentPress(cam,{0,0,0},GizmoPart::RotateZ);
        REQUIRE(g.beginSplineDrag(scene,owner,sel,cam,kWidth,kHeight,1,p.x,p.y));
        const auto center=project(cam,{0,0,0}); const double radius=std::hypot(p.x-center.x,p.y-center.y);
        REQUIRE(g.updateSplineDrag(scene,sel,cam,kWidth,kHeight,static_cast<f32>(center.x+radius*0.5),static_cast<f32>(center.y-radius*std::sqrt(3.0)/2)));
        u32 welded=kInvalidU32; CHECK(g.endSplineDrag(scene,sel,&welded));
        CHECK_MSG(welded==kInvalidU32,"Only completed single-vertex Move may auto-weld; Rotate must preserve coincident independent endpoints");
        CHECK(scene.splineData(owner)->cage.vertices.size()==4); CHECK(scene.splineData(owner)->cage.segments.size()==2);
        CHECK(scene.undoDepth()==1); REQUIRE(scene.undo()); CHECK(componentSplineExact(*scene.splineData(owner),data));
    });
    t.run("component/spline Pivot Edit disables tangent Scale",[]{
        SceneStore scene; const auto data=componentSplineData(); const auto owner=componentSplineOwner(scene,data); auto cam=camera();
        spline_edit::SplineSelection sel; sel.vertices={0}; TransformGizmo g; g.setPivotEdit(true);
        const auto p=componentPress(cam,{0,0,0},GizmoPart::ScaleUniform);
        const bool begun=g.beginSplineDrag(scene,owner,sel,cam,kWidth,kHeight,1,p.x,p.y);
        CHECK_MSG(!begun,"No Scale in Pivot Edit applies to tangent-bearing spline vertices");
        if (begun) g.cancelSplineDrag(scene);
        CHECK(componentSplineExact(*scene.splineData(owner),data));
    });
    t.run("component/polygon axis Scale uses farthest selected boundary",[]{
        SceneStore scene; const auto owner=componentOwner(scene); auto cam=camera(); auto mesh=componentQuad();
        for (auto& vertex:mesh.positions) vertex.x*=4;
        const auto before=mesh; auto topo=mesh_edit::LogicalMeshTopology::build(mesh);
        mesh_edit::ComponentSelection sel; sel.vertices={0,1,2,3}; TransformGizmo g;
        const auto p=componentPress(cam,{0,0,0},GizmoPart::ScaleX);
        REQUIRE(g.beginComponentDrag(scene,owner,mesh,topo,sel,mesh_edit::EditMode::Vertex,cam,kWidth,kHeight,1,p.x,p.y));
        REQUIRE(g.updateComponentDrag(scene,mesh,topo,cam,kWidth,kHeight,p.x+40,p.y));
        // A 1-unit outward drag increases farthest boundary distance 4 -> 5.
        for (u32 i=0;i<4;++i) {
            CHECK_NEAR(mesh.positions[i].x,before.positions[i].x*1.25,2e-6);
            CHECK_NEAR(mesh.positions[i].y,before.positions[i].y,0);
        }
        g.cancelComponentDrag(mesh); CHECK(componentMeshExact(mesh,before));
    });
    t.run("component/spline axis Scale uses selected tangent span",[]{
        SceneStore scene; auto data=componentSplineData(); data.cage.segments[0].ha={4,1,0};
        const auto owner=componentSplineOwner(scene,data); auto cam=camera(); spline_edit::SplineSelection sel; sel.vertices={0};
        TransformGizmo g; const auto p=componentPress(cam,{0,0,0},GizmoPart::ScaleX);
        REQUIRE(g.beginSplineDrag(scene,owner,sel,cam,kWidth,kHeight,1,p.x,p.y));
        REQUIRE(g.updateSplineDrag(scene,sel,cam,kWidth,kHeight,p.x+40,p.y));
        const auto* after=scene.splineData(owner); REQUIRE(after);
        CHECK(vecNear(after->cage.vertices[0].pos,{0,0,0},0));
        CHECK_MSG(vecNear(after->cage.segments[0].ha,{5,1,0},2e-6),"1-unit axis drag must extend the 4-unit selected tangent boundary to 5, not 8");
        g.cancelSplineDrag(scene); CHECK(componentSplineExact(*scene.splineData(owner),data));
    });
}
// END COMPONENT TESTS

// BEGIN OBJECT TESTS
// Adapter for the one public command emitted by endDrag. The real SceneStore
// history executes both Undo and Redo; no gizmo or scene operation is mocked.
int objectFinish(TransformGizmo& gizmo, SceneStore& scene) {
    CommandBus bus;
    int dispatches = 0;
    CommandSchema schema{"transform.commitDelta", "Commit the authored gesture delta", {}};
    auto& parameter=schema.params.emplace_back();
    parameter.name="delta";
    parameter.type=ArgType::TransformDelta;
    bus.registerCommand(std::move(schema), [&](const auto& args) {
        ++dispatches;
        auto delta = std::get<TransformDeltaEntry>(args.at("delta"));
        scene.commitTransformDelta(std::move(delta));
        return CommandResult{};
    });
    gizmo.endDrag(scene, bus);
    return dispatches;
}

Vec3d objectPoint(const Mat4d& a, Vec3d p) {
    return {a.m[0]*p.x+a.m[4]*p.y+a.m[8]*p.z+a.m[12],
            a.m[1]*p.x+a.m[5]*p.y+a.m[9]*p.z+a.m[13],
            a.m[2]*p.x+a.m[6]*p.y+a.m[10]*p.z+a.m[14]};
}
Vec3d objectVector(const Mat4d& a, Vec3d p) {
    return {a.m[0]*p.x+a.m[4]*p.y+a.m[8]*p.z,
            a.m[1]*p.x+a.m[5]*p.y+a.m[9]*p.z,
            a.m[2]*p.x+a.m[6]*p.y+a.m[10]*p.z};
}
Mat4d objectInverse(const Mat4d& a) {
    const double d=determinant3(a);
    REQUIRE(std::isfinite(d) && std::abs(d)>1e-30);
    Mat4d b=Mat4d::identity();
    b.m[0]=(a.m[5]*a.m[10]-a.m[9]*a.m[6])/d;
    b.m[4]=(a.m[8]*a.m[6]-a.m[4]*a.m[10])/d;
    b.m[8]=(a.m[4]*a.m[9]-a.m[8]*a.m[5])/d;
    b.m[1]=(a.m[9]*a.m[2]-a.m[1]*a.m[10])/d;
    b.m[5]=(a.m[0]*a.m[10]-a.m[8]*a.m[2])/d;
    b.m[9]=(a.m[8]*a.m[1]-a.m[0]*a.m[9])/d;
    b.m[2]=(a.m[1]*a.m[6]-a.m[5]*a.m[2])/d;
    b.m[6]=(a.m[4]*a.m[2]-a.m[0]*a.m[6])/d;
    b.m[10]=(a.m[0]*a.m[5]-a.m[4]*a.m[1])/d;
    const Vec3d t=objectVector(b,{-a.m[12],-a.m[13],-a.m[14]});
    b.m[12]=t.x;b.m[13]=t.y;b.m[14]=t.z;
    return b;
}
Mat4d objectAbout(Vec3d pivot, const Mat4d& linear) {
    return multiply(translation(pivot),multiply(linear,translation(-pivot)));
}
CanonicalMesh objectBox() {
    CanonicalMesh m;
    for (int c=0;c<8;++c) m.positions.push_back({(c&1)?1.0f:-1.0f,(c&2)?0.5f:-0.5f,(c&4)?0.75f:-0.75f});
    m.indices={0,2,3,0,3,1, 4,5,7,4,7,6, 0,1,5,0,5,4,
               2,6,7,2,7,3, 0,4,6,0,6,2, 1,3,7,1,7,5};
    m.bounds.min={-1,-0.5f,-0.75f};m.bounds.max={1,0.5f,0.75f};
    return m;
}
bool objectMeshExact(const CanonicalMesh& a,const CanonicalMesh& b) {
    if(a.indices!=b.indices || a.positions.size()!=b.positions.size()) return false;
    for(size_t i=0;i<a.positions.size();++i)
        if(std::memcmp(&a.positions[i],&b.positions[i],sizeof(Vec3f))!=0) return false;
    return true;
}
struct ObjectState { EntityId id; Mat4d local,world,pivot; EntityId parent; };
std::vector<ObjectState> objectCapture(const SceneStore& s) {
    std::vector<ObjectState> out;
    for(auto id:s.entityIds())out.push_back({id,localOf(s,id),worldOf(s,id),pivotOf(s,id),s.parentOf(id)});
    return out;
}
struct ObjectFixture {
    SceneStore scene;
    std::vector<CanonicalMesh> meshes{objectBox()};
    std::vector<EntityId> roots;
    std::vector<ObjectState> before;
    Mat4d rigid=rotationZ(0.31);
    Vec3d pivot{};
    explicit ObjectFixture(int kind,bool shear) {
        Mat4d stretch=scaling({1.5,1.1,0.8});
        if(shear){stretch.m[4]=0.35;stretch.m[1]=0.35;}
        const Mat4d frame=multiply(rigid,stretch);
        auto make=[&](std::string name,Vec3d pos,EntityId parent=EntityId::invalid(),Mat4d lin=Mat4d::identity()) {
            EntityCreateDesc d;d.name=std::move(name);d.kind=EntityKind::Mesh;d.meshIndex=0;
            d.local=multiply(translation(pos),lin);d.parent=parent;
            d.pivot=translation({0.23,-0.17,0.09});d.localSphere={0,0,0,1.35f};
            return scene.createEntity(d);
        };
        if(kind==0) {
            roots={make("single",{-1,0.25,0.5},EntityId::invalid(),frame)};
            scene.setSelection(roots);
        } else if(kind==1) {
            roots={make("left",{-3,-0.25,0.5},EntityId::invalid(),frame),make("right",{2,0.75,-0.5},EntityId::invalid(),frame)};
            scene.setSelection(roots);
        } else if(kind==2) {
            const auto parent=make("selected-parent",{-1,0.25,0.5},EntityId::invalid(),frame);
            const auto child=addEntity(scene,"selected-child",translation({0.3,-0.25,0.1}),parent);
            addEntity(scene,"grandchild",translation({0.2,0.1,-0.1}),child,Mat4d::identity(),EntityKind::Group);
            roots={parent};const std::array selection{parent,child};scene.setSelection(selection);
        } else {
            const auto parent=addEntity(scene,"unselected-parent",multiply(translation({0.8,-0.4,0.2}),multiply(rotationZ(0.17),scaling({2,2,2}))),EntityId::invalid(),Mat4d::identity(),EntityKind::Group);
            const auto child=make("selected-nested-child",{-0.4,0.3,0.1},parent,multiply(rotationZ(0.14),stretch));
            roots={child};scene.setSelection(roots);
        }
        make("stationary",{6,-3,1});
        evaluate(scene);scene.clearHistory();before=objectCapture(scene);
        for(auto id:roots) pivot=pivot+objectPoint(multiply(worldOf(scene,id),pivotOf(scene,id)),{0,0,0});
        pivot=pivot*(1.0/static_cast<double>(roots.size()));
    }
    bool moves(EntityId id) const {
        for(auto root:roots)if(root==id || scene.isAncestorOf(root,id))return true;
        return false;
    }
    double span(Vec3d axis) const {
        double result=0;
        for(auto id:roots)for(auto p:meshes[0].positions) {
            auto d=objectPoint(worldOf(scene,id),{p.x,p.y,p.z})-pivot;
            result=std::max(result,std::abs(d.x*axis.x+d.y*axis.y+d.z*axis.z));
        }
        return result;
    }
};
struct ObjectGesture { Vec2f press,release; Mat4d delta; GizmoPart part; };
ObjectGesture objectGesture(const ObjectFixture& f,const ViewportCamera& cam,CoordSpace space,int operation) {
    const Mat4d basis=space==CoordSpace::World?Mat4d::identity():f.rigid;
    const double unit=7.5*cam.worldPerPixelAt(f.pivot,kHeight);
    const Vec3d axis=objectVector(basis,{1,0,0});
    Vec3d sample;Mat4d delta=Mat4d::identity();GizmoPart part=GizmoPart::None;
    if(operation==0){sample={4.5,1,0};delta=translation(axis*0.7);part=GizmoPart::MoveX;}
    if(operation==1){sample={6.5,6.5,0};delta=objectAbout(f.pivot,rotationZ(0.23));part=GizmoPart::RotateZ;}
    if(operation==2){sample={8.5,1,0};delta=objectAbout(f.pivot,multiply(basis,multiply(scaling({1.3,1,1}),objectInverse(basis))));part=GizmoPart::ScaleX;}
    const Vec3d start=f.pivot+objectVector(basis,sample*unit);
    Vec3d end=objectPoint(delta,start);
    if(operation==2)end=start+axis*(f.span(axis)*0.3);
    return {project(cam,start),project(cam,end),delta,part};
}
void objectCheckRestored(const ObjectFixture& f) {
    for(const auto& b:f.before) {
        REQUIRE(f.scene.isAlive(b.id));
        CHECK(matrixExact(localOf(f.scene,b.id),b.local));
        CHECK(matrixExact(pivotOf(f.scene,b.id),b.pivot));
        CHECK(f.scene.parentOf(b.id)==b.parent);
    }
}
void runObjectTests(Suite& t) {
    const std::array<const char*,4> arrangements{"single-root","multi-root","parent-child","nested-child"};
    const std::array<const char*,3> operations{"move","rotate","scale"};
    for(int arrangement=0;arrangement<4;++arrangement) for(bool shear:{false,true})
    for(auto space:{CoordSpace::World,CoordSpace::Object})for(int operation=0;operation<3;++operation) {
        const std::string label=std::string("object/")+arrangements[arrangement]+"/"+(shear?"sheared/":"stretched/")+(space==CoordSpace::World?"world/":"object/")+operations[operation];
        t.run(label,[=] {
            ObjectFixture f(arrangement,shear);TransformGizmo g;g.setCoordSpace(space);const auto cam=camera();
            Vec3d pivot;Mat4d basis;REQUIRE(g.computeFrame(f.scene,pivot,basis));
            CHECK(vecNear(pivot,f.pivot));CHECK(matrixNear(basis,space==CoordSpace::World?Mat4d::identity():f.rigid,2e-8));
            CHECK_NEAR(determinant3(basis),1.0,2e-8);
            const auto gesture=objectGesture(f,cam,space,operation);
            REQUIRE(g.hitTest(f.scene,cam,kWidth,kHeight,1,gesture.press.x,gesture.press.y)==gesture.part);
            REQUIRE(g.beginDrag(f.scene,cam,kWidth,kHeight,1,gesture.press.x,gesture.press.y,false,f.meshes));
            for(int repeat=0;repeat<6;++repeat){g.updateDrag(f.scene,cam,kWidth,kHeight,gesture.release.x,gesture.release.y,false,f.meshes);evaluate(f.scene);}
            std::vector<Mat4d> after;
            for(const auto& b:f.before) {
                const Mat4d expected=f.moves(b.id)?multiply(gesture.delta,b.world):b.world;
                CHECK_MSG(matrixNear(worldOf(f.scene,b.id),expected,2e-5),"analytic world delta, once per selected root");
                if(std::find(f.roots.begin(),f.roots.end(),b.id)==f.roots.end())CHECK(matrixExact(localOf(f.scene,b.id),b.local));
                CHECK(matrixExact(pivotOf(f.scene,b.id),b.pivot));
                after.push_back(localOf(f.scene,b.id));
            }
            if(operation==1) {
                // Rigid rotations preserve the complete Gram matrix, including authored shear.
                for(auto id:f.roots) {
                    const auto old=std::find_if(f.before.begin(),f.before.end(),[&](const auto& b){return b.id==id;});
                    for(int i=0;i<3;++i)for(int j=0;j<3;++j) {
                        double beforeDot=0,afterDot=0;
                        for(int k=0;k<3;++k){beforeDot+=old->world.m[i*4+k]*old->world.m[j*4+k];afterDot+=worldOf(f.scene,id).m[i*4+k]*worldOf(f.scene,id).m[j*4+k];}
                        CHECK_NEAR(afterDot,beforeDot,2e-7);
                    }
                }
            }
            CHECK(objectFinish(g,f.scene)==1);CHECK(f.scene.undoDepth()==1);CHECK(f.scene.redoDepth()==0);
            CHECK(!g.isDragging());CHECK(g.activePart()==GizmoPart::None);CHECK(!g.hasActiveSnapTarget());
            REQUIRE(f.scene.undo());evaluate(f.scene);objectCheckRestored(f);CHECK(f.scene.undoDepth()==0);
            REQUIRE(f.scene.redo());evaluate(f.scene);
            for(size_t i=0;i<f.before.size();++i)CHECK(matrixExact(localOf(f.scene,f.before[i].id),after[i]));
            CHECK(objectMeshExact(f.meshes[0],objectBox()));
        });
        t.run(label+"/cancel",[=] {
            ObjectFixture f(arrangement,shear);TransformGizmo g;g.setCoordSpace(space);const auto cam=camera();
            const auto gesture=objectGesture(f,cam,space,operation);
            REQUIRE(g.beginDrag(f.scene,cam,kWidth,kHeight,1,gesture.press.x,gesture.press.y,false,f.meshes));
            g.updateDrag(f.scene,cam,kWidth,kHeight,gesture.release.x,gesture.release.y,false,f.meshes);
            g.cancelDrag(f.scene);evaluate(f.scene);objectCheckRestored(f);
            CHECK(f.scene.undoDepth()==0);CHECK(f.scene.redoDepth()==0);CHECK(f.scene.historyBytes()==0);
            CHECK(!g.isDragging());CHECK(g.activePart()==GizmoPart::None);CHECK(!g.hasActiveSnapTarget());
            g.updateDrag(f.scene,cam,kWidth,kHeight,gesture.release.x+30,gesture.release.y-20,false,f.meshes);
            CHECK(objectFinish(g,f.scene)==0);evaluate(f.scene);objectCheckRestored(f);CHECK(f.scene.undoDepth()==0);
            CHECK(objectMeshExact(f.meshes[0],objectBox()));
        });
        t.run(label+"/no-motion",[=] {
            ObjectFixture f(arrangement,shear);TransformGizmo g;g.setCoordSpace(space);const auto cam=camera();
            const auto gesture=objectGesture(f,cam,space,operation);
            REQUIRE(g.beginDrag(f.scene,cam,kWidth,kHeight,1,gesture.press.x,gesture.press.y,false,f.meshes));
            g.updateDrag(f.scene,cam,kWidth,kHeight,gesture.press.x,gesture.press.y,false,f.meshes);
            CHECK(objectFinish(g,f.scene)==0);CHECK(f.scene.undoDepth()==0);CHECK(f.scene.redoDepth()==0);
            for(const auto& b:f.before){CHECK(matrixNear(localOf(f.scene,b.id),b.local,1e-12));CHECK(matrixExact(pivotOf(f.scene,b.id),b.pivot));}
        });
    }

    // Z-only rotations would make World and Object rotation axes coincide.
    // These oblique Perspective drags distinguish World X from authored Object X.
    for(int arrangement=0;arrangement<4;++arrangement)for(auto space:{CoordSpace::World,CoordSpace::Object})
    t.run(std::string("object/rotate-x-distinguishes-space/")+arrangements[arrangement]+"/"+(space==CoordSpace::World?"world":"object"),[=] {
        ObjectFixture f(arrangement,true);TransformGizmo g;g.setCoordSpace(space);
        auto cam=camera(ViewKind::Perspective);cam.setTargetAndAngles(f.pivot,0.65,0.42,30);
        cam.updateMatrices(static_cast<f32>(kWidth)/kHeight,{0,0,0});
        const auto basis=space==CoordSpace::World?Mat4d::identity():f.rigid;
        const double unit=7.5*cam.worldPerPixelAt(f.pivot,kHeight);
        const auto start=f.pivot+objectVector(basis,Vec3d{0,6.5,6.5}*unit);
        Mat4d rx=Mat4d::identity();const double angle=0.28,c=std::cos(angle),sn=std::sin(angle);
        rx.m[5]=c;rx.m[6]=sn;rx.m[9]=-sn;rx.m[10]=c;
        const auto delta=objectAbout(f.pivot,multiply(basis,multiply(rx,objectInverse(basis))));
        const auto press=project(cam,start),release=project(cam,objectPoint(delta,start));
        REQUIRE(g.hitTest(f.scene,cam,kWidth,kHeight,1,press.x,press.y)==GizmoPart::RotateX);
        REQUIRE(g.beginDrag(f.scene,cam,kWidth,kHeight,1,press.x,press.y,false,f.meshes));
        for(int repeat=0;repeat<4;++repeat)g.updateDrag(f.scene,cam,kWidth,kHeight,release.x,release.y,false,f.meshes);
        evaluate(f.scene);
        for(const auto& old:f.before)CHECK(matrixNear(worldOf(f.scene,old.id),f.moves(old.id)?multiply(delta,old.world):old.world,4e-5));
        CHECK(objectFinish(g,f.scene)==1);CHECK(f.scene.undoDepth()==1);
        REQUIRE(f.scene.undo());evaluate(f.scene);objectCheckRestored(f);
        REQUIRE(f.scene.redo());evaluate(f.scene);
        for(const auto& old:f.before)CHECK(matrixNear(worldOf(f.scene,old.id),f.moves(old.id)?multiply(delta,old.world):old.world,4e-5));
    });

    for(auto space:{CoordSpace::World,CoordSpace::Object})for(bool uniform:{false,true})
    t.run(std::string("object/scale-minimum/")+(space==CoordSpace::World?"world/":"object/")+(uniform?"uniform":"axis"),[=] {
        ObjectFixture f(0,true);TransformGizmo g;g.setCoordSpace(space);const auto cam=camera();
        Vec3d p;Mat4d b;REQUIRE(g.computeFrame(f.scene,p,b));
        const Vec3d axis=objectVector(b,{1,0,0});const double span=f.span(axis);
        const double unit=7.5*cam.worldPerPixelAt(p,kHeight);
        const Vec3d wp=p+objectVector(b,(uniform?Vec3d{0.6,0.6,0}:Vec3d{8.5,1,0})*unit);
        const Vec2f press=project(cam,wp);
        REQUIRE(g.hitTest(f.scene,cam,kWidth,kHeight,1,press.x,press.y)==(uniform?GizmoPart::ScaleUniform:GizmoPart::ScaleX));
        REQUIRE(g.beginDrag(f.scene,cam,kWidth,kHeight,1,press.x,press.y,false,f.meshes));
        const Vec2f low=uniform?Vec2f{press.x-900,press.y+900}:project(cam,wp-axis*(20*span));
        g.updateDrag(f.scene,cam,kWidth,kHeight,low.x,low.y,false,f.meshes);evaluate(f.scene);
        const auto id=f.roots[0];const double lowDet=determinant3(worldOf(f.scene,id));
        CHECK(std::isfinite(lowDet)&&lowDet>0);
        CHECK(matrixNear(multiply(worldOf(f.scene,id),objectInverse(worldOf(f.scene,id))),Mat4d::identity(),2e-8));
        // The numerical floor is precision-dependent. Observe it, then require
        // extra inward travel to clamp without storing a reversal dead zone.
        const auto clamped=worldOf(f.scene,id);
        const Vec2f lower=uniform?Vec2f{low.x-100,low.y+100}:project(cam,wp-axis*(30*span));
        g.updateDrag(f.scene,cam,kWidth,kHeight,lower.x,lower.y,false,f.meshes);evaluate(f.scene);
        CHECK(matrixNear(worldOf(f.scene,id),clamped,2e-9));
        const Vec2f reverse=uniform?Vec2f{lower.x+1,lower.y-1}:project(cam,wp-axis*(30*span)+axis*0.01);
        g.updateDrag(f.scene,cam,kWidth,kHeight,reverse.x,reverse.y,false,f.meshes);evaluate(f.scene);
        CHECK_MSG(determinant3(worldOf(f.scene,id))>lowDet*1.001,"one-pixel/short reverse motion immediately grows from minimum");
        CHECK(std::isfinite(determinant3(worldOf(f.scene,id))));
        g.cancelDrag(f.scene);evaluate(f.scene);objectCheckRestored(f);CHECK(f.scene.undoDepth()==0);
    });

    for(int axis:{0,1,2})t.run("object/positive-scale-axis-"+std::to_string(axis),[=] {
        SceneStore s;const auto id=addEntity(s);s.selectSingle(id);evaluate(s);
        auto cam=camera(axis==2?ViewKind::Front:ViewKind::Right);TransformGizmo g;
        Vec3d v=axis==0?Vec3d{8.5,1,0}:(axis==1?Vec3d{1,8.5,0}:Vec3d{0,1,8.5});
        Vec3d direction=axis==0?Vec3d{1,0,0}:(axis==1?Vec3d{0,1,0}:Vec3d{0,0,1});
        const Vec3d start=v*(7.5*cam.worldPerPixelAt({0,0,0},kHeight));const auto press=project(cam,start);
        REQUIRE(g.beginDrag(s,cam,kWidth,kHeight,1,press.x,press.y));
        CHECK(g.activePart()==(axis==0?GizmoPart::ScaleX:(axis==1?GizmoPart::ScaleY:GizmoPart::ScaleZ)));
        const auto low=project(cam,start-direction*100.0);g.updateDrag(s,cam,kWidth,kHeight,low.x,low.y);evaluate(s);
        const double clamped=localOf(s,id).m[axis*5];
        CHECK(determinant3(localOf(s,id))>0);CHECK(std::isfinite(clamped)&&clamped>0&&clamped<1);
        const auto rev=project(cam,start-direction*99.99);g.updateDrag(s,cam,kWidth,kHeight,rev.x,rev.y);evaluate(s);
        CHECK(localOf(s,id).m[axis*5]>clamped);g.cancelDrag(s);CHECK(matrixExact(localOf(s,id),Mat4d::identity()));
    });

    for(int operation:{0,1}) t.run(std::string("object/pivot-edit/")+operations[operation],[=] {
        ObjectFixture f(3,true);TransformGizmo g;g.setPivotEdit(true);const auto cam=camera();
        const auto gesture=objectGesture(f,cam,CoordSpace::Object,operation);
        REQUIRE(g.beginDrag(f.scene,cam,kWidth,kHeight,1,gesture.press.x,gesture.press.y,false,f.meshes));
        g.updateDrag(f.scene,cam,kWidth,kHeight,gesture.release.x,gesture.release.y,false,f.meshes);evaluate(f.scene);
        for(const auto& old:f.before) {
            CHECK(matrixExact(localOf(f.scene,old.id),old.local));CHECK(matrixNear(worldOf(f.scene,old.id),old.world));
            if(f.moves(old.id)) {
                const Mat4d wanted=multiply(objectInverse(old.world),multiply(gesture.delta,multiply(old.world,old.pivot)));
                CHECK(matrixNear(pivotOf(f.scene,old.id),wanted,2e-5));
            } else CHECK(matrixExact(pivotOf(f.scene,old.id),old.pivot));
        }
        CHECK(objectMeshExact(f.meshes[0],objectBox()));CHECK(objectFinish(g,f.scene)==1);CHECK(f.scene.undoDepth()==1);
        REQUIRE(f.scene.undo());evaluate(f.scene);objectCheckRestored(f);
    });
    t.run("object/pivot-cancel-restores-authored-frame-and-pivot",[] {
        ObjectFixture f(0,true);TransformGizmo g;g.setPivotEdit(true);const auto cam=camera();const auto gesture=objectGesture(f,cam,CoordSpace::Object,0);
        REQUIRE(g.beginDrag(f.scene,cam,kWidth,kHeight,1,gesture.press.x,gesture.press.y));
        g.updateDrag(f.scene,cam,kWidth,kHeight,gesture.release.x,gesture.release.y);g.cancelDrag(f.scene);evaluate(f.scene);
        objectCheckRestored(f);CHECK(f.scene.undoDepth()==0);
    });
    t.run("object/cancel-after-pivot-toggle-restores-both-authored-matrices",[] {
        ObjectFixture f(0,true);TransformGizmo g;const auto cam=camera();const auto gesture=objectGesture(f,cam,CoordSpace::World,0);
        REQUIRE(g.beginDrag(f.scene,cam,kWidth,kHeight,1,gesture.press.x,gesture.press.y));
        g.updateDrag(f.scene,cam,kWidth,kHeight,gesture.release.x,gesture.release.y);g.setPivotEdit(true);g.cancelDrag(f.scene);evaluate(f.scene);
        objectCheckRestored(f);CHECK(f.scene.undoDepth()==0);
    });

    for(bool cancel:{false,true})t.run(std::string("object/ctrl-duplicate/")+(cancel?"cancel":"one-undo-descendant-geometry"),[=] {
        ObjectFixture f(2,true);f.meshes.reserve(32);const auto source=f.roots[0];
        const auto child=f.scene.childrenOf(source).at(0);f.scene.setMeshIndex(child,0,{0,0,0,1.35f});evaluate(f.scene);
        f.before=objectCapture(f.scene);const auto originalSelection=f.scene.selectedEntities();const auto oldCount=f.scene.count();
        f.scene.setCloneMeshCallback([&](u32 index){REQUIRE(index<f.meshes.size());f.meshes.push_back(f.meshes[index]);return static_cast<u32>(f.meshes.size()-1);});
        TransformGizmo g;const auto cam=camera();const auto gesture=objectGesture(f,cam,CoordSpace::World,0);
        REQUIRE(g.beginDrag(f.scene,cam,kWidth,kHeight,1,gesture.press.x,gesture.press.y,true,f.meshes));
        REQUIRE(f.scene.selectedRoots().size()==1);const auto copy=f.scene.selectedRoots()[0];CHECK(copy!=source);
        const auto copiedSubtree=f.scene.subtreeOf(copy);CHECK(copiedSubtree.size()==3);CHECK(f.scene.count()==oldCount+3);
        const auto copyGuid=f.scene.guids()[f.scene.toDense(copy)];const auto copiedChild=f.scene.childrenOf(copy).at(0);
        CHECK(f.scene.parentOf(copiedChild)==copy);
        const auto rootMesh=f.scene.meshIndices()[f.scene.toDense(copy)];const auto childMesh=f.scene.meshIndices()[f.scene.toDense(copiedChild)];
        REQUIRE(rootMesh<f.meshes.size());REQUIRE(childMesh<f.meshes.size());CHECK(rootMesh!=0);CHECK(childMesh!=0);CHECK(childMesh!=rootMesh);
        CHECK(objectMeshExact(f.meshes[rootMesh],f.meshes[0]));CHECK(objectMeshExact(f.meshes[childMesh],f.meshes[0]));
        g.updateDrag(f.scene,cam,kWidth,kHeight,gesture.release.x,gesture.release.y,false,f.meshes);evaluate(f.scene);
        CHECK(matrixNear(worldOf(f.scene,copy),multiply(gesture.delta,f.before[0].world),2e-5));
        for(const auto& old:f.before)CHECK(matrixExact(localOf(f.scene,old.id),old.local));
        if(cancel) {
            g.cancelDrag(f.scene);evaluate(f.scene);CHECK(f.scene.count()==oldCount);CHECK(f.scene.selectedEntities()==originalSelection);
            CHECK(f.scene.undoDepth()==0);CHECK(f.scene.redoDepth()==0);objectCheckRestored(f);
            CHECK(!f.scene.findByGuid(copyGuid).isValid());
        } else {
            const auto final=localOf(f.scene,copy);CHECK(objectFinish(g,f.scene)==0);CHECK(f.scene.undoDepth()==1);
            REQUIRE(f.scene.undo());evaluate(f.scene);CHECK(f.scene.count()==oldCount);CHECK(!f.scene.findByGuid(copyGuid).isValid());
            REQUIRE(f.scene.redo());evaluate(f.scene);const auto restored=f.scene.findByGuid(copyGuid);REQUIRE(restored.isValid());
            CHECK(f.scene.count()==oldCount+3);CHECK(matrixExact(localOf(f.scene,restored),final));CHECK(f.scene.childrenOf(restored).size()==1);
            f.meshes[rootMesh].positions[0].x+=8;CHECK(objectMeshExact(f.meshes[0],objectBox()));CHECK(objectMeshExact(f.meshes[childMesh],objectBox()));
        }
    });
    t.run("object/ctrl-press-release-zero-motion-no-copies-no-undo",[] {
        ObjectFixture f(0,false);TransformGizmo g;const auto cam=camera();const auto gesture=objectGesture(f,cam,CoordSpace::World,0);const auto count=f.scene.count();
        REQUIRE(g.beginDrag(f.scene,cam,kWidth,kHeight,1,gesture.press.x,gesture.press.y,true,f.meshes));
        objectFinish(g,f.scene);CHECK(f.scene.count()==count);CHECK(f.scene.undoDepth()==0);CHECK(f.scene.selectedRoots()==f.roots);
    });

    for(auto space:{CoordSpace::World,CoordSpace::Object})for(int operation:{0,1,2})
    t.run(std::string("object/symmetry/")+(space==CoordSpace::World?"world/":"object/")+operations[operation],[=] {
        SceneStore s;std::vector<CanonicalMesh> meshes{objectBox()};
        const Mat4d ownerFrame=multiply(translation({0.5,-0.75,0.2}),rotationZ(0.27));
        EntityCreateDesc ownerDesc;ownerDesc.name="symmetry";ownerDesc.kind=EntityKind::Symmetry;ownerDesc.local=ownerFrame;
        const auto owner=s.createEntity(ownerDesc);
        EntityCreateDesc d;d.name="authored-source";d.parent=owner;d.meshIndex=0;
        d.local=multiply(translation({1.2,0.4,0}),rotationZ(0.14));d.pivot=translation({0.17,-0.08,0.1});
        const auto source=s.createEntity(d);s.selectSingle(source);evaluate(s);
        const Mat4d beforeWorld=worldOf(s,source),beforeLocal=localOf(s,source),beforePivot=pivotOf(s,source);
        const Mat4d mirror=multiply(ownerFrame,multiply(scaling({-1,1,1}),objectInverse(ownerFrame)));
        s.setActiveSymmetryOccurrence({source,owner,mirror,true});
        TransformGizmo g;g.setCoordSpace(space);const auto cam=camera();Vec3d pivot;Mat4d basis;
        REQUIRE(g.computeFrame(s,pivot,basis));CHECK(vecNear(pivot,objectPoint(multiply(mirror,multiply(beforeWorld,beforePivot)),{0,0,0}),1e-8));
        // World space has an independently known identity basis. In Object space
        // use the public orientation, but validate delta conjugation independently.
        const auto axis=objectVector(basis,{1,0,0});const auto yaxis=objectVector(basis,{0,1,0});
        const double sx=std::abs(axis.x)>=std::abs(axis.y)?(axis.x>=0?1:-1):(axis.y>=0?1:-1);
        const double sy=std::abs(yaxis.x)>=std::abs(yaxis.y)?(yaxis.x>=0?1:-1):(yaxis.y>=0?1:-1);
        const double unit=7.5*cam.worldPerPixelAt(pivot,kHeight);
        const Vec3d v=operation==0?Vec3d{4.5,1,0}:(operation==1?Vec3d{6.5,6.5,0}:Vec3d{8.5,1,0});
        const Vec3d start=pivot+(axis*(v.x*sx)+yaxis*(v.y*sy))*unit;
        const auto press=project(cam,start);const auto expectedPart=operation==0?GizmoPart::MoveX:(operation==1?GizmoPart::RotateZ:GizmoPart::ScaleX);
        REQUIRE(g.hitTest(s,cam,kWidth,kHeight,1,press.x,press.y)==expectedPart);
        REQUIRE(g.beginDrag(s,cam,kWidth,kHeight,1,press.x,press.y,false,meshes));
        // Editing live occurrence metadata after press must not replace the frozen map.
        s.setActiveSymmetryOccurrence({source,owner,Mat4d::identity(),true});
        Mat4d displayedDelta;Vec3d end;
        if(operation==0){displayedDelta=translation(axis*0.6);end=start+axis*0.6;}
        else if(operation==1){displayedDelta=objectAbout(pivot,rotationZ(0.19));end=objectPoint(displayedDelta,start);}
        else {
            double span=0;for(auto p:meshes[0].positions){const auto rel=objectPoint(multiply(mirror,beforeWorld),{p.x,p.y,p.z})-pivot;span=std::max(span,std::abs(rel.x*axis.x+rel.y*axis.y+rel.z*axis.z));}
            displayedDelta=objectAbout(pivot,multiply(basis,multiply(scaling({1.2,1,1}),objectInverse(basis))));end=start+axis*(sx*span*0.2);
        }
        const auto release=project(cam,end);g.updateDrag(s,cam,kWidth,kHeight,release.x,release.y,false,meshes);evaluate(s);
        const Mat4d expectedSource=multiply(objectInverse(mirror),multiply(displayedDelta,multiply(mirror,beforeWorld)));
        CHECK(matrixNear(worldOf(s,source),expectedSource,3e-5));
        CHECK(matrixNear(multiply(mirror,worldOf(s,source)),multiply(displayedDelta,multiply(mirror,beforeWorld)),3e-5));
        CHECK(matrixExact(pivotOf(s,source),beforePivot));CHECK(objectFinish(g,s)==1);CHECK(s.undoDepth()==1);
        REQUIRE(s.undo());evaluate(s);CHECK(matrixExact(localOf(s,source),beforeLocal));
        REQUIRE(s.redo());evaluate(s);CHECK(matrixNear(worldOf(s,source),expectedSource,3e-5));
    });

    t.run("object/frozen-press-projection-during-camera-navigation",[] {
        ObjectFixture f(0,false);TransformGizmo g;auto cam=camera();const auto gesture=objectGesture(f,cam,CoordSpace::World,0);
        REQUIRE(g.beginDrag(f.scene,cam,kWidth,kHeight,1,gesture.press.x,gesture.press.y));
        g.updateDrag(f.scene,cam,kWidth,kHeight,gesture.release.x,gesture.release.y);const auto accepted=localOf(f.scene,f.roots[0]);
        cam.pan(70,-40,static_cast<f32>(kHeight));cam.zoom(2);cam.updateMatrices(static_cast<f32>(kWidth)/kHeight,{0,0,0});
        g.updateDrag(f.scene,cam,kWidth,kHeight,gesture.release.x,gesture.release.y);
        CHECK_MSG(matrixNear(localOf(f.scene,f.roots[0]),accepted,1e-10),"same accepted pointer retains frozen press projection despite camera change");
        g.cancelDrag(f.scene);objectCheckRestored(f);
    });
}
// END OBJECT TESTS
} // namespace gizmo_tests

int main(int argc, char** argv) {
    gizmo_tests::Suite suite;
    if (argc > 1) suite.filter = argv[1];
    gizmo_tests::activeSuite = &suite;
    gizmo_tests::runSelectionTests(suite);
    gizmo_tests::runHitTests(suite);
    gizmo_tests::runComponentTests(suite);
    gizmo_tests::runObjectTests(suite);
    std::cout << "SUMMARY cases=" << suite.cases << " passed=" << suite.passed << " failed=" << suite.failed
              << " assertions=" << suite.checks << " failed_assertions=" << suite.failedChecks << '\n';
    return suite.cases == 0 ? 2 : (suite.failed ? 1 : 0);
}
