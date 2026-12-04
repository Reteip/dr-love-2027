import copy
import math
import unittest
from pathlib import Path

import drlove_scene as scene_tool


SCENES = Path(__file__).resolve().parents[1] / "scenes"


class CostumeSceneTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.export = scene_tool.load(SCENES / "Defribilator_Proto/fusion_export.json")
        cls.wiring = scene_tool.load(SCENES / "Defribilator_Proto/wiring.json")

    def test_placements_keep_source_and_existing_led_indices(self):
        before = copy.deepcopy(self.export)
        scene, warnings = scene_tool.build_scene(self.export, self.wiring)
        self.assertEqual(self.export, before)
        self.assertEqual([(s["start"], s["count"]) for s in scene["strips"]],
                         [(0, 49), (49, 25), (74, 25), (99, 72), (171, 64)])
        self.assertTrue(any("benaderd" in warning for warning in warnings))

        matrix = sorted((led for led in self.export["leds"] if "_px" in led["name"]),
                        key=lambda led: led["name"])
        for source, led in zip(matrix, scene["leds"][171:]):
            x, y, z = source["pos"]
            for value, expected in zip(led["p"], (x, -z - 120, y + 1200)):
                self.assertAlmostEqual(value, expected, places=3)
        self.assertEqual(scene["strips"][-1]["display_offset"], [0, -5, 0])

        band = next(mesh for mesh in scene["meshes"] if mesh["name"] == "Hoofdband_tassenband")
        self.assertLess(max(abs(v) for v in band["positions"][0::3]), 100)
        self.assertGreater(min(band["positions"][2::3]), 1650)
        self.assertLess(max(band["positions"][2::3]), 1740)

    def test_matrix_ledmap_and_segments_match_wled_layout(self):
        scene, _ = scene_tool.build_scene(self.export, self.wiring)
        ledmap, moved = scene_tool.make_ledmap(scene)
        segments = scene_tool.make_segments(scene)["seg"]

        matrix_leds = scene["leds"][171:235]
        expected_matrix = [
            171 + i for i, _ in sorted(
                enumerate(matrix_leds),
                key=lambda pair: (-pair[1]["p"][2], pair[1]["p"][0]),
            )
        ]
        self.assertEqual((ledmap["width"], ledmap["height"], moved), (8, 8, 0))
        self.assertEqual(ledmap["map"][:64], expected_matrix)
        self.assertEqual(ledmap["map"][64:], list(range(171)))
        self.assertEqual(sorted(ledmap["map"]), list(range(235)))
        self.assertEqual(segments, [
            {"id": 0, "start": 0, "stop": 8, "startY": 0, "stopY": 8, "n": "Matrix"},
            {"id": 1, "start": 64, "stop": 113, "n": "Bak_rondom"},
            {"id": 2, "start": 113, "stop": 138, "n": "Schouder_rechts"},
            {"id": 3, "start": 138, "stop": 163, "n": "Schouder_links"},
            {"id": 4, "start": 163, "stop": 235, "n": "Hoofd"},
        ])

    def test_shoulder_guides_remove_tessellation_zigzags(self):
        for name, guide in self.wiring["mesh_guides"].items():
            if "Schouder" not in name:
                continue
            with self.subTest(strip=name):
                mesh = next(mesh for mesh in self.export["meshes"] if mesh["name"] == name)
                path = scene_tool.mesh_guide(mesh, guide)
                self.assertAlmostEqual(scene_tool.polyline_length(path), 180, delta=3)
                self.assertGreater(path[-1][1] - path[0][1], 170)

    def test_costume_meshes_and_heart_decals_have_valid_geometry(self):
        meshes = scene_tool.wearer_meshes()
        for mesh in meshes:
            with self.subTest(mesh=mesh["name"]):
                positions = mesh["positions"]
                self.assertTrue(all(math.isfinite(value) for value in positions))
                self.assertEqual(len(positions) % 3, 0)
                self.assertEqual(len(mesh["indices"]) % 3, 0)
                self.assertGreaterEqual(min(mesh["indices"]), 0)
                self.assertLess(max(mesh["indices"]), len(positions) // 3)
                self.assertGreaterEqual(min(positions[2::3]), 0)
                self.assertLess(max(positions[2::3]), 1800)
        for mesh in meshes:
            if mesh["name"].startswith("Hartjes_broek_"):
                self.assertGreater(len(mesh["indices"]), 1000)
                self.assertGreater(min(mesh["positions"][2::3]), 100)
                self.assertLess(max(mesh["positions"][2::3]), 1000)

    def test_missing_guide_mesh_and_degenerate_paths_fail_explicitly(self):
        wiring = copy.deepcopy(self.wiring)
        wiring["mesh_guides"]["niet_bestaand"] = {"mode": "linear", "axis": 1}
        with self.assertRaisesRegex(ValueError, "niet_bestaand"):
            scene_tool.build_scene(self.export, wiring)
        with self.assertRaisesRegex(ValueError, "geen lengte"):
            scene_tool.mesh_guide({"name": "vlak", "positions": [0, 0, 0, 1, 0, 0]},
                                  {"mode": "linear", "axis": 1})


class VisibilityAndCoatTests(unittest.TestCase):
    @staticmethod
    def _cavity(front_name):
        walls = [("Wand_achter", 0, 22, 0, 50, 4, 50), ("Wand_l", -22, 0, 0, 4, 50, 50),
                 ("Wand_r", 22, 0, 0, 4, 50, 50), ("Wand_onder", 0, 0, -22, 50, 50, 4),
                 ("Wand_boven", 0, 0, 22, 50, 50, 4), (front_name, 0, -22, 0, 50, 4, 50)]
        return [scene_tool._box(n, [1, 1, 1], *rest) for n, *rest in walls]

    def test_led_in_closed_cavity_is_hidden_but_visible_behind_window(self):
        strips = [{"name": "S"}]
        closed = [{"s": 0, "p": [0, 0, 0]}]
        scene_tool.mark_hidden(closed, strips, self._cavity("Wand_voor"))
        self.assertEqual(closed[0].get("h"), 1)

        meshes = self._cavity("Spiegel")
        window = [m for m in meshes if m["name"] == "Spiegel"]
        behind = [{"s": 0, "p": [0, 0, 0]}]
        scene_tool.mark_hidden(behind, strips, [m for m in meshes if m not in window], windows=window)
        self.assertNotIn("h", behind[0])

    def test_display_projection_hides_leds_behind_protrusions(self):
        lid = scene_tool._box("Klep", [1, 1, 1], 0, 0, 0, 100, 100, 10)
        knuckle = scene_tool._box("Klep", [1, 1, 1], 0, 0, -58, 20, 20, 20)
        leds = [{"s": 0, "p": [0, 0, 40]}, {"s": 0, "p": [0, 0, -40]}]
        surface = {"meshes": ["Klep"], "max_mm": 30, "max_shift_mm": 9, "beyond": "hide"}
        scene_tool.project_display(leds, 0, [lid, knuckle], surface)
        self.assertNotIn("h", leds[0])
        self.assertEqual(leds[1].get("h"), 1)

    def test_open_coat_lies_over_straps_and_leaves_front_open(self):
        strap = [[0, 140, 1300], [150, 60, 1300]]
        coat = scene_tool._Coat(scene_tool.COAT_SECTIONS, scene_tool.COAT_OPENING, strap)
        self.assertGreater(coat.point(1300, math.pi)[1], 140)
        side = coat.point(1300, math.pi / 2 + math.atan2(60, 150))
        self.assertGreater(math.hypot(side[0], side[1]), math.hypot(150, 60))
        jacket = next(m for m in scene_tool.wearer_meshes(drape=strap) if m["name"] == "Rode_labjas")
        front = [jacket["positions"][i:i + 3] for i in range(0, len(jacket["positions"]), 3)]
        self.assertFalse(any(abs(x) < 80 and y < 0 and 1170 <= z <= 1350 for x, y, z in front))


class LightTests(unittest.TestCase):
    def test_lights_link_meshes_and_unique_trigger(self):
        cob = scene_tool._box("LED_COB_400_Pad", [1, 1, 1], 0, 0, 0, 5, 5, 5)
        knop = dict(scene_tool._box("Knop_kop_wit", [1, 1, 1], 9, 0, 0, 5, 5, 5), component="Pad:1+Knop:2")
        other = dict(scene_tool._box("Knop_kop_wit", [1, 1, 1], 19, 0, 0, 5, 5, 5), component="Pad:1+Knop:1")
        warnings = []
        lights = scene_tool.attach_lights([cob, knop, other], [{
            "name": "COB", "meshes": ["LED_COB_"], "hz": 10,
            "trigger": {"name": "Knop_kop_wit", "component": "Pad:1+Knop:2", "label": "voor"}}], warnings)
        self.assertEqual(warnings, [])
        self.assertEqual((cob["light"], knop["trigger"]), (0, 0))
        self.assertNotIn("trigger", other)
        self.assertEqual(lights[0]["hz"], 10)
        self.assertTrue(lights[0]["trigger"])

    def test_controls_push_into_housing_and_report_missing(self):
        box = scene_tool._box
        kop = dict(box("Knop_kop_wit", [1, 1, 1], 0, 0, 10, 5, 5, 2), component="Pad:1+Knop:1")
        huis = dict(box("Knop_huis", [1, 1, 1], 0, 0, 0, 8, 8, 8), component="Pad:1+Knop:1")
        arcade = dict(box("Knop24_rechts", [1, 1, 1], 50, 0, 0, 5, 5, 5), component="Arcade:1")
        warnings = []
        controls = scene_tool.attach_controls([kop, huis, arcade], [
            {"name": "Knop_kop_wit", "component": "Pad:1+Knop:1", "label": "K1", "action": {"ladder": [0, 1]}},
            {"name": "Knop24_rechts", "component": "Arcade:1", "action": {"wled": 1}, "push": [0, 1, 0]},
            {"name": "Knop_kop_wit", "component": "Pad:1+Knop:9", "label": "weg", "action": {"power": True}}],
            warnings)
        self.assertEqual((kop["control"], arcade["control"]), (0, 1))
        self.assertNotIn("control", huis)
        self.assertEqual([c["push"] for c in controls], [[0, 0, -1], [0, 1, 0]])
        self.assertEqual(len(warnings), 1)
        self.assertIn("weg", warnings[0])

    def test_trigger_nearest_to_thumb_and_glow_on_nearest_cover(self):
        box = scene_tool._box
        cob = box("LED_COB_400_Pad", [1, 1, 1], 0, 0, 0, 2, 2, 40)
        near_ring = box("Diffuser_pad_ring", [1, 1, 1], 3, 0, 0, 2, 10, 40)
        far_ring = box("Diffuser_pad_ring", [1, 1, 1], 300, 0, 0, 2, 10, 40)
        knoppen = [dict(box("Knop_kop_wit", [1, 1, 1], x, 0, 0, 5, 5, 5), component=f"Pad:1+Knop:{i}")
                   for i, x in enumerate((10, 40, 70))]
        duim = box("Persoon_duim_links", [1, 1, 1], 75, 0, 0, 5, 5, 5)
        warnings = []
        scene_tool.attach_lights([cob, near_ring, far_ring, *knoppen, duim], [{
            "name": "COB", "meshes": ["LED_COB_"],
            "glow_through": [{"parts": ["LED_COB_400_Pad"], "covers": ["Diffuser_pad_ring"]}],
            "trigger": {"name": "Knop_kop_wit", "component": "Pad:1", "nearest_to": "Persoon_duim_links"}}],
            warnings)
        self.assertEqual(warnings, [])
        self.assertEqual([k.get("trigger") for k in knoppen], [None, None, 0])
        self.assertEqual(near_ring["glow"]["light"], 0)
        self.assertGreater(len(near_ring["glow"]["points"]), 1)
        self.assertNotIn("glow", far_ring)
        # glow points cover the whole strip length, not only its 8 corner vertices
        zs = cob["positions"][2::3]
        gpts = near_ring["glow"]["points"]
        for z in range(int(min(zs)), int(max(zs)) + 1, 2):
            self.assertLess(min(math.dist((0, 0, z), p) for p in gpts), 6)

    def test_loop_normals_point_outward_perpendicular(self):
        box = scene_tool._box
        # rectangular COB loop in the XZ plane (thin in y), 200 x 100 mm
        sides = [box("c", [1] * 3, 0, 0, 50, 200, 1, 4), box("c", [1] * 3, 0, 0, -50, 200, 1, 4),
                 box("c", [1] * 3, 100, 0, 0, 4, 1, 100), box("c", [1] * 3, -100, 0, 0, 4, 1, 100)]
        pts = [(100, 0, 10), (-100, 0, -20), (30, 0, 50), (-60, 0, -50)]
        self.assertEqual(scene_tool.loop_normals(sides, pts),
                         [[1.0, 0.0, 0.0], [-1.0, 0.0, 0.0], [0.0, 0.0, 1.0], [0.0, 0.0, -1.0]])


if __name__ == "__main__":
    unittest.main()
