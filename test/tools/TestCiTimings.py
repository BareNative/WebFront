import contextlib
import io
import json
import pathlib
import re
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
        status = main(list(arguments))
    output.flush()
    text = output.buffer.getvalue().decode("utf-8")
    return (status, text) if "--budget" in arguments else text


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

    def test_the_budget(self):
        report = self.write("test-results-1.xml", REPORT)
        limits = {"default": 10, "worker": {"Linux": 100, "macOS": 20}, "cases": [{"name": "Slow.*", "seconds": 80, "reason": "slow"}]}
        budget = self.write("budget.json", json.dumps(limits))
        self.assertEqual(run("--junit", report, "--budget", budget, "--platform", "Linux"), (0, "4 executions within their budget\n"))
        status, text = run("--junit", report, "--budget", budget, "--platform", "macOS")
        self.assertEqual((status, text), (1, "All the cases: 78 s of worker time, for a budget of 20 s on macOS\n"))
        # A system without a budget is a mistake of the caller, not a pass.
        status, text = run("--junit", report, "--budget", budget, "--platform", "Windows")
        self.assertEqual((status, text), (1, "No worker time budget for Windows: Linux, macOS\n"))
        # The name is matched whole, and a case that failed is not reported a second time.
        limits["cases"][0]["name"], limits["default"] = "Slow", 1
        status, text = run("--junit", report, "--budget", self.write("budget.json", json.dumps(limits)))
        self.assertEqual((status, text), (1, "Slow | piped: 75.0 s, for a budget of 1 s\n"))
        self.assertEqual(run("--junit", str(self.root / "none.xml"), "--budget", budget)[0], 1)

    def test_the_budgets_of_the_repository(self):
        budget = json.loads(pathlib.Path(__file__).with_name("case-budgets.json").read_text(encoding="utf-8"))
        self.assertEqual(set(budget["worker"]), {"Linux", "Windows-scenes", "Windows-unit", "Windows-web", "macOS"})
        for case in budget["cases"]:
            re.compile(case["name"])
            self.assertGreater(case["seconds"], budget["default"], case["name"])
            self.assertTrue(case["reason"], case["name"])

    def test_durations(self):
        self.assertEqual(duration(59.4), "59 s")
        self.assertEqual(duration(3600), "60 min 00 s")



class Workflow(unittest.TestCase):
    def test_the_budget_is_checked_only_where_a_test_step_wrote_a_report(self):
        # A pull request of documents runs no case of the native scenes: its job has nothing to check (#966).
        workflow = (pathlib.Path(__file__).parents[2] / ".github/workflows/BuildAndTest.yml").read_text(encoding="utf-8")

        def runs(step, part, standard):
            body = re.search(rf"\n      - name: {re.escape(step)}\n(.*?)(?=\n      - |\Z)", workflow, re.DOTALL)
            self.assertIsNotNone(body, step)
            expression = re.search(r"^        if: (.+)$", body[1], re.MULTILINE)[1]
            values = {"github.event_name": "pull_request", "env.FULL_TIER": "false", "env.WEBFRONT_PART": part, "env.WEBFRONT_STANDARD": standard}
            expression = re.sub(r"(?:github|env)\.\w+", lambda name: repr(values[name[0]]), expression)
            return eval(expression.replace("&&", " and ").replace("||", " or "), {"__builtins__": {}})

        for part in ("all", "unit", "web", "scenes"):
            for standard in ("true", "false"):
                reported = runs("Fast tests", part, standard) or runs("Test C++ and native browser integration", part, standard)
                with self.subTest(part=part, standard=standard):
                    self.assertEqual(runs("Check the time budget of the cases", part, standard), reported)


if __name__ == "__main__":
    unittest.main()
