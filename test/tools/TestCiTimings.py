import contextlib
import io
import json
import pathlib
import tempfile
import unittest

from CiTimings import duration, main

REPORT = """<?xml version="1.0" encoding="UTF-8"?>
<testsuite name="Linux" tests="4">
  <testcase name="Quick" classname="Quick" time="0.5" status="run"/>
  <testcase name="Slow | piped" classname="Slow" time="75" status="run"/>
  <testcase name="Broken" classname="Broken" time="2" status="fail"><failure message=""/></testcase>
  <testcase name="Absent" classname="Absent" time="0" status="notrun"><skipped/></testcase>
</testsuite>
"""


def run(*arguments):
    output = io.TextIOWrapper(io.BytesIO(), encoding="utf-8")
    with contextlib.redirect_stdout(output):
        main(list(arguments))
    output.flush()
    return output.buffer.getvalue().decode("utf-8")


class CiTimingsTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = pathlib.Path(directory.name)

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return str(path)

    def test_the_summary_of_two_passes(self):
        self.write("test-results-1.xml", REPORT)
        self.write("test-results-2.xml", REPORT.replace('time="0.5"', 'time="3.5"'))
        self.write("build/CMakeFiles/4.4.4/CMakeCXXCompiler.cmake",
                   'set(CMAKE_CXX_COMPILER_ID "MSVC")\nset(CMAKE_CXX_COMPILER_VERSION "19.52.1")\n')
        stats = self.write("stats.json", json.dumps({"stats": {"cache_hits": {"counts": {"C/C++": 9}},
                                                               "cache_misses": {"counts": {"C/C++": 1}}}}))
        text = run("--junit", str(self.root / "test-results-*.xml"), "--phase", "Build=312", "--phase", "Tests=",
                   "--build-dir", str(self.root / "build"), "--sccache-stats", stats, "--slowest", "2")
        self.assertIn("Compiler: MSVC 19.52.1.", text)
        self.assertIn("Compiler cache: 9 hits, 1 misses (90 % hits).", text)
        self.assertIn("Build: 5 min 12 s.", text)
        self.assertNotIn("Tests:  ", text)
        self.assertIn("Tests: 8 executions, 2 failed, 2 skipped, 2 min 38 s of worker time.", text)
        self.assertIn("| Slow \\| piped | 75.0 s |\n| Quick | 3.5 s |\n", text)
        self.assertNotIn("Broken |", text)

    def test_a_job_that_stopped_before_its_tests(self):
        stats = self.write("stats.json", "not json")
        text = run("--junit", str(self.root / "none-*.xml"), "--phase", "Build=8", "--sccache-stats", stats,
                   "--build-dir", str(self.root))
        self.assertIn("No CTest report", text)
        self.assertIn("Build: 8 s.", text)
        self.assertNotIn("Compiler", text)

    def test_durations(self):
        self.assertEqual(duration(59.4), "59 s")
        self.assertEqual(duration(3600), "60 min 00 s")


if __name__ == "__main__":
    unittest.main()
