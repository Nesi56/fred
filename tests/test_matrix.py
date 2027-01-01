"""The engine's packed matrices against plain multiplication, for every kind of weights its model files hold.

These do not need the model: tests/matrix.c makes up the matrices and prints what is wrong.
"""
import os, subprocess, tempfile, unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent


class TestMatrix(unittest.TestCase):
    def right(self, program):
        run = subprocess.run([program], capture_output=True, text=True, timeout=120)
        self.assertEqual((run.stdout, run.returncode), ("", 0), run.stderr)

    def test_as_built_for_this_computer(self):
        make = subprocess.run(["make", "tests/matrix"], cwd=HERE, capture_output=True, text=True)
        self.assertEqual(make.returncode, 0, make.stderr)
        self.right(HERE / "tests/matrix")

    def test_in_plain_c(self):
        """What a processor without the fast instructions runs."""
        with tempfile.TemporaryDirectory() as folder:
            program = Path(folder) / "matrix"
            build = subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-O2", "-Wall", "-Wno-psabi", "tests/matrix.c", "engine/matrix.c", "-lm", "-o", program], cwd=HERE, capture_output=True, text=True)
            self.assertEqual((build.returncode, build.stderr), (0, ""))
            self.right(program)


if __name__ == "__main__":
    unittest.main()
