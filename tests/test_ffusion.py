"""Prueba python/ffusion.py con el programa de verdad."""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "python"))
import ffusion


class Scripting(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)

    def path(self, name):
        return os.path.join(self.dir.name, name)

    def test_builds_exports_and_reopens(self):
        p = ffusion.Project()
        box = p.add("box", size=(1, 1, 1), name="caja")
        code = p.add("python", box, code="geo.points = [(x * a, y, z) for x, y, z in geo.points]", a=4.0)
        p.animate(box, "center", {1: (0, 0, 0), 3: (0, 2, 0)})
        p.export(self.path("a.obj"), frames=(1, 3))
        with open(self.path("a_0003.obj"), encoding="utf-8") as f:
            points = [tuple(map(float, l.split()[1:4])) for l in f if l.startswith("v ")]
        self.assertEqual(max(x for x, _, _ in points), 2)
        self.assertEqual(max(y for _, y, _ in points), 2.5)
        p.save(self.path("p.ffp"))
        again = ffusion.Project(self.path("p.ffp"))
        self.assertEqual(again.node("caja")["id"], box)
        self.assertEqual(again.data["display"], code)
        self.assertIn("8 puntos", again.info())
        self.assertEqual(sorted(os.listdir(self.dir.name)), ["a_0001.obj", "a_0002.obj", "a_0003.obj", "p.ffp"])

    def test_renders(self):
        p = ffusion.Project()
        p.add("sphere")
        p.render(self.path("a.png"), size=(64, 48), final=True, samples=1)
        self.assertGreater(os.path.getsize(self.path("a.png")), 500)

    def test_a_value_can_be_called_type(self):
        p = ffusion.Project()
        bent = p.add("deform", p.add("box"), type="twist")
        p.set(bent, type="taper")
        self.assertIn("8 puntos", p.info())

    def test_errors_reach_python(self):
        p = ffusion.Project()
        p.add("python", code="x = 1 / 0")
        with self.assertRaisesRegex(ffusion.Error, "ZeroDivisionError"):
            p.info()
        with self.assertRaises(ffusion.Error):
            p.connect("nada", 1)


if __name__ == "__main__":
    unittest.main()
