"""What the engine makes of a tool call, whatever pieces it comes in: tests/calls.c, which needs no model."""
import subprocess, unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent


class TestCalls(unittest.TestCase):
    def test_every_argument_is_its_own(self):
        make = subprocess.run(["make", "tests/calls"], cwd=HERE, capture_output=True, text=True)
        self.assertEqual((make.returncode, make.stderr), (0, ""))
        run = subprocess.run([HERE / "tests/calls"], capture_output=True, text=True, timeout=60)
        self.assertEqual((run.stdout, run.returncode), ("", 0), run.stderr)


if __name__ == "__main__":
    unittest.main()
