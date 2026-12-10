#!/usr/bin/env python3
"""Run source-appearance binding regressions without a FreeCAD GUI."""

from collections import Counter
import importlib.util
from pathlib import Path
import unittest

MODULE = Path(__file__).resolve().parents[1] / "payload/usr/share/f3d-clip/sw_appearance.py"
SPEC = importlib.util.spec_from_file_location("sw_appearance", MODULE)
appearance = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(appearance)


class SourceAppearanceTests(unittest.TestCase):
    def setUp(self):
        self.catalog = appearance.AppearanceCatalog.__new__(appearance.AppearanceCatalog)
        self.catalog.stats = Counter()
        self.record = {
            "source": "/fixtures/part.SLDPRT", "configuration": "默认", "material": None,
            "bodies": [
                {"node": 3, "rgb_srgb": [1, 0, 0], "transparency": 0, "face_overrides": []},
                {"node": 9, "rgb_srgb": [0, 0, 1], "transparency": 0.5, "face_overrides": []},
            ],
        }

    def test_nonuniform_mesh_does_not_get_arbitrary_body_color(self):
        self.assertIsNone(self.catalog.for_piece(self.record))

    def test_body_count_mismatch_does_not_shift_colors(self):
        self.assertIsNone(self.catalog.for_piece(self.record, ordinal=0, body_count=1))

    def test_body_binding_and_transparency(self):
        material = self.catalog.for_piece(self.record, ordinal=1, body_count=2)
        self.assertEqual(material["pbrMetallicRoughness"]["baseColorFactor"], [0, 0, 1, 0.5])
        self.assertEqual(material["extras"]["solidworks"]["body_node"], 9)
        self.assertEqual(material["alphaMode"], "BLEND")

    def test_missing_color_is_not_invented_from_material_name(self):
        self.record["bodies"][0]["rgb_srgb"] = None
        self.record["material"] = {"name": "brass", "swatch_srgb_hex": "a58400"}
        self.assertIsNone(self.catalog.for_piece(self.record, ordinal=0, body_count=2))

    def test_material_is_selected_by_saved_configuration(self):
        xml = b'''<materials><material name="lib|red" matid="1"/>
            <material name="lib|blue" matid="2"/>
            <configuration name="A" material="lib|red|1"/>
            <configuration name="B" material="lib|blue|2"/></materials>'''
        self.assertEqual(appearance.material_tree(xml, "b")["name"], "lib|blue")
        self.assertIsNone(appearance.material_tree(xml, "missing"))
        self.assertIsNone(appearance.material_tree(xml, ""))

    def test_srgb_is_decoded_for_gltf_linear_factor(self):
        self.assertAlmostEqual(appearance.srgb_to_linear(0.5), 0.21404114048223255)

    def test_face_overrides_are_reported_as_unmapped(self):
        self.record["bodies"][0]["face_overrides"] = [{"node": 7, "rgb_srgb": [0, 1, 0]}]
        self.catalog.for_piece(self.record, ordinal=0, body_count=2)
        self.assertEqual(self.catalog.stats["pieces_with_unmapped_face_overrides"], 1)


if __name__ == "__main__":
    unittest.main()
