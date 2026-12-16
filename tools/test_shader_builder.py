"""Run with python -m unittest discover -s tools from the agrb root."""
import tempfile
import unittest
from pathlib import Path

import shader_builder as sb


class ShaderGroups(unittest.TestCase):
    def test_group_product_preserves_ids(self):
        groups = {"light": {"plain": [], "hard": ["shadow", "point"]},
                  "samples": {"single": [], "ms": ["ms"], "adaptive": ["ms", "share"]}}
        stages = sb.normalize_stages([{"fs": {"src": "x.frag", "variant_groups": groups}}])
        self.assertEqual(len(stages[0].variants), 6)
        bits = {"shadow": 1, "point": 2, "ms": 4, "share": 8}
        with tempfile.TemporaryDirectory() as folder:
            header = Path(folder) / "shaders.h"
            shader = sb.ShaderDesc("test", 42, stages, Path(folder))
            sb.generate_header(header, "demo", bits, [shader])
            ids = {k: int(v.removesuffix("ULL"), 16) for line in header.read_text().splitlines()
                   if line.startswith("#define ") for _, k, v in [line.split()]}
            prefix = "AS_DEMO_TEST_FS_"
            self.assertEqual(ids[prefix + "SINGLE"], 42 << 32 | 2 << 24)
            self.assertEqual(ids[prefix + "HARD_ADAPTIVE"], ids[prefix + "BASE_ID"] |
                             ids[prefix + "MASK_LIGHT_HARD"] | ids[prefix + "MASK_SAMPLES_ADAPTIVE"])
            self.assertEqual(ids[prefix + "MASK_SAMPLES_ADAPTIVE"], 12)

    def test_invalid_groups(self):
        for groups in [{}, {"a": []}, {"a": {"x": [], "y": []}},
                       {"a": {"on": ["x"]}, "b": {"on": ["x"]}},
                       {"a": {"x-y": ["x"], "x_y": ["y"]}}]:
            with self.subTest(groups=groups), self.assertRaises(sb.ShaderBuildError):
                sb.expand_groups(groups)
        with self.assertRaises(sb.ShaderBuildError):
            sb.normalize_stages([{"fs": {"src": "x", "variants": [], "variant_groups": {"a": {"x": []}}}}])

    def test_stage_bit_boundary(self):
        self.assertEqual(len(sb.parse_variants({str(i): [] for i in range(24)})), 24)
        with self.assertRaises(sb.ShaderBuildError):
            sb.parse_variants({str(i): [] for i in range(25)})
        with self.assertRaises(sb.ShaderBuildError):
            sb.parse_variants([{"x": []}, {"x": []}])
