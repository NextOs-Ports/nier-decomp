import importlib.util
from pathlib import Path
import unittest


path = Path(__file__).resolve().parents[1] / "tools/shaders/prepare_lod_translator.py"
spec = importlib.util.spec_from_file_location("nier_shader_prepare", path)
prepare = importlib.util.module_from_spec(spec)
spec.loader.exec_module(prepare)


class PredicatePushTest(unittest.TestCase):
    def test_comparison_is_on_value_not_stack(self):
        lines = []
        for opcode, op in [(20, "=="), (21, "!="), (22, ">"), (23, ">=")]:
            lines.append(f"case {opcode}: p = va.w {op} 0.0 && vb.w == 0.0; r = va.x {op} 0.0 && vb.x == 0.0;")
        unrelated = "case 42: p = va.w != 0.0 && vb.w == 0.0;"
        result = prepare.correct_predicate_push("\n".join(lines + [unrelated])).splitlines()
        self.assertEqual(result[0], lines[0])
        self.assertEqual(result[-1], unrelated)
        for line, op in zip(result[1:4], ["!=", ">", ">="]):
            self.assertIn(f"va.w == 0.0 && vb.w {op} 0.0", line)
            self.assertIn(f"va.x == 0.0 && vb.x {op} 0.0", line)
        corrected = "\n".join(result)
        self.assertEqual(prepare.correct_predicate_push(corrected), corrected)
