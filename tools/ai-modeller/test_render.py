"""Focused CPU renderer checks; no browser or GPU is involved."""

import copy
import json
import tempfile
import unittest
from pathlib import Path

import numpy as np
from PIL import Image

import render


def square(z, material):
    return {"id": f"square-{z}", "material": material,
            "vertices": [[-1, -1, z], [1, -1, z], [1, 1, z], [-1, 1, z]],
            "faces": [[0, 1, 2], [0, 2, 3]], "controls": {}, "curves": []}


class RendererTests(unittest.TestCase):
    def setUp(self):
        self.scene = {"name": "Occlusion test", "units": "mm",
                      "materials": [{"name": "red", "color": [0.8, 0.1, 0.1]},
                                    {"name": "blue", "color": [0.1, 0.1, 0.8]}],
                      "parts": [square(1, 0), square(0, 1)]}
        self.camera = render.make_camera("front", render.scene_points(self.scene), 160, 160,
                                         {"target": [0, 0, 0], "span": 2.5})

    def test_depth_is_independent_of_draw_order(self):
        first, depth, mask = render.render_scene(self.scene, self.camera)
        reverse = {**self.scene, "parts": list(reversed(self.scene["parts"]))}
        second, reversed_depth, _ = render.render_scene(reverse, self.camera)
        np.testing.assert_array_equal(np.array(first), np.array(second))
        np.testing.assert_array_equal(depth, reversed_depth)
        self.assertEqual(depth[80, 80], 1)
        self.assertTrue(mask[80, 80])
        self.assertGreater(first.getpixel((80, 80))[0], first.getpixel((80, 80))[2])

    def test_hidden_curve_is_occluded_until_xray(self):
        scene = copy.deepcopy(self.scene)
        scene["parts"][1]["controls"] = {"a": [-0.8, 0, 0], "b": [0.8, 0, 0]}
        scene["parts"][1]["curves"] = [{"a": "a", "b": "b", "ha": [0.5, 0, 0], "hb": [-0.5, 0, 0]}]
        clean, _, _ = render.render_scene(scene, self.camera, "shaded")
        hidden, _, _ = render.render_scene(scene, self.camera, "cage")
        xray, _, _ = render.render_scene(scene, self.camera, "cage", xray=True)
        np.testing.assert_array_equal(np.array(clean), np.array(hidden))
        self.assertFalse(np.array_equal(np.array(clean), np.array(xray)))

    def test_real_cubic_handles_change_the_rendered_curve(self):
        part = self.scene["parts"][0]
        part["controls"] = {"a": [-0.8, -0.5, 1], "b": [0.8, -0.5, 1]}
        curve = {"a": "a", "b": "b", "ha": [0, 1.4, 0], "hb": [0, 1.4, 0]}
        part["curves"] = [curve]
        samples = render.curve_geometry(part, curve, self.camera.pixels_per_unit)
        self.assertGreater(samples[:, 1].max(), 0.54)
        result, _, _ = render.render_scene(self.scene, self.camera, "cage")
        rgb = np.array(result)
        curve_pixels = np.all(rgb == render.CAGE_COLOR, axis=2)
        self.assertTrue(curve_pixels[40:55, 74:87].any())
        self.assertFalse(curve_pixels[107:115, 74:87].any())

    def test_front_axis_convention(self):
        points = self.camera.project(np.array([[0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, 1]]))
        self.assertGreater(points[1, 0], points[0, 0])
        self.assertLess(points[2, 1], points[0, 1])
        self.assertGreater(points[3, 2], points[0, 2])

    def test_studio_preserves_geometry_and_two_sided_visibility(self):
        diagnostic, depth, mask = render.render_scene(self.scene, self.camera)
        explicit, _, _ = render.render_scene(self.scene, self.camera, lighting="diagnostic")
        np.testing.assert_array_equal(np.array(diagnostic), np.array(explicit))
        studio, studio_depth, studio_mask = render.render_scene(self.scene, self.camera, lighting="studio")
        np.testing.assert_array_equal(depth, studio_depth)
        np.testing.assert_array_equal(mask, studio_mask)
        np.testing.assert_array_equal(np.array(diagnostic)[~mask], np.array(studio)[~mask])
        self.assertFalse(np.array_equal(np.array(diagnostic)[mask], np.array(studio)[mask]))
        reversed_scene = copy.deepcopy(self.scene)
        for part in reversed_scene["parts"]:
            part["faces"] = [list(reversed(face)) for face in part["faces"]]
        reverse, reverse_depth, reverse_mask = render.render_scene(reversed_scene, self.camera, lighting="studio")
        np.testing.assert_array_equal(np.array(studio), np.array(reverse))
        np.testing.assert_array_equal(studio_depth, reverse_depth)
        np.testing.assert_array_equal(studio_mask, reverse_mask)
        first, _, _ = render.render_scene(self.scene, self.camera, "silhouette")
        second, _, _ = render.render_scene(self.scene, self.camera, "silhouette", lighting="studio")
        np.testing.assert_array_equal(np.array(first), np.array(second))

    def test_studio_material_parameters_affect_highlights_and_stay_finite(self):
        lights = render.make_studio_lighting(self.camera)
        normals = np.array([lights.halves[0], self.camera.direction, self.camera.right])
        base = render.color_to_linear(np.array([0.55, 0.32, 0.42]))
        glossy = render.studio_color(normals, base, lights, 0.15, 0.0)
        rough = render.studio_color(normals, base, lights, 0.85, 0.0)
        metal = render.studio_color(normals, base, lights, 0.15, 1.0)
        self.assertGreater(glossy[0].mean(), rough[0].mean(), "Polish should strengthen the aligned highlight")
        self.assertFalse(np.allclose(glossy, metal), "Metallic must affect the material response")
        for rgb in (glossy, rough, metal):
            self.assertTrue(np.isfinite(rgb).all())
            self.assertTrue(((rgb >= 0) & (rgb <= 1)).all())
        for name, value in (("roughness", float("nan")), ("metallic", 1.1)):
            scene = copy.deepcopy(self.scene)
            scene["materials"][0][name] = value
            with self.assertRaisesRegex(ValueError, name):
                render.render_scene(scene, self.camera, lighting="studio")

    def test_wire_and_unfinished_surfaces_show_in_shaded_preview(self):
        part = {"id": "wire", "vertices": [], "faces": [], "surface": False,
                "controls": {"a": [-0.5, 0, 0], "b": [0.5, 0, 0]},
                "curves": [{"a": "a", "b": "b", "ha": [0.3, 0, 0], "hb": [-0.3, 0, 0]}],
                "freeHandles": {"a": {"in": [0, 0.7, 0], "out": [0, -0.7, 0]}}}
        scene = {**self.scene, "parts": [part]}
        shaded, _, mask = render.render_scene(scene, self.camera)
        self.assertTrue(np.all(np.array(shaded) == render.CAGE_COLOR, axis=2).any())
        self.assertFalse(mask.any(), "Wire curves do not create a surface mask")
        part["surface"] = True
        part["surfaceError"] = "Surface Builder: cage cells unresolved"
        unfinished, _, _ = render.render_scene(scene, self.camera)
        np.testing.assert_array_equal(np.array(shaded), np.array(unfinished))
        silhouette, _, mask = render.render_scene(scene, self.camera, "silhouette")
        self.assertTrue(np.all(np.array(silhouette) == 255))
        self.assertFalse(mask.any())
        controls, _, _ = render.render_scene(scene, self.camera, "controls", handles=True)
        handle_pixels = np.all(np.array(controls) == render.HANDLE_COLOR, axis=2)
        self.assertTrue(handle_pixels[30:70, 45:52].any(), "Unused incoming handle must be visible")
        self.assertFalse(handle_pixels[90:130, 45:52].any(), "Segment-owned outgoing side hides its free handle")

    def test_cli_writes_views_calibrated_reference_and_depth(self):
        with tempfile.TemporaryDirectory(prefix="frame-cpu-render-test-") as temporary:
            directory = Path(temporary)
            (directory / "scene.json").write_text(json.dumps(self.scene))
            Image.new("RGB", (160, 160), (250, 240, 230)).save(directory / "reference.png")
            cameras = {"views": {"front": {"target": [0, 0, 0], "span": 2.5,
                       "reference": {"path": "reference.png", "opacity": 0.3}}}}
            (directory / "cameras.json").write_text(json.dumps(cameras))
            output = directory / "out"
            status = render.main(["--input", str(directory / "scene.json"), "--output", str(output),
                                  "--views", ",".join(render.VIEW_DIRECTIONS), "--width", "160", "--height", "160",
                                  "--camera-json", str(directory / "cameras.json"), "--save-depth"])
            self.assertEqual(status, 0)
            report = json.loads((output / "render-report.json").read_text())
            self.assertTrue(report["views"]["front"]["camera"]["explicit"])
            self.assertEqual(len(report["views"]), 7)
            self.assertEqual(np.load(output / "front-depth.npy")[80, 80], 1)
            for name in ("montage.png", "front-mask.png", "front-overlay.png", "front-comparison.png"):
                self.assertTrue((output / name).is_file())
            Image.new("RGB", (200, 160)).save(directory / "wrong-aspect.png")
            with self.assertRaisesRegex(ValueError, "aspect ratio"):
                render.load_reference(directory / "wrong-aspect.png", (160, 160))


if __name__ == "__main__":
    unittest.main()
