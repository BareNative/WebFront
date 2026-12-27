"""The parsing and aggregation of the start-up measurement (#857), without starting an application."""
import json
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import StartupBenchmark as bench  # noqa: E402


class Size(unittest.TestCase):
    def test_the_size_of_the_program_is_said_in_both_units(self):
        self.assertEqual(bench.size_line("app", 1572864), "app: 1572864 bytes (1.50 MiB)")


class Trace(unittest.TestCase):
    def test_milestones_of_the_application_window(self):
        self.assertEqual(bench.parse_milestone("WebFront startup: view created at 200 ms (session 73 ms)"), ("view created", 200))
        self.assertEqual(bench.parse_milestone("WebFront startup: page bridge ready at 469 ms\n"), ("page bridge ready", 469))

    def test_secondary_windows_and_other_lines_are_ignored(self):
        self.assertIsNone(bench.parse_milestone("WebFront startup (other.html): window shown at 9 ms (session 1 ms)"))
        self.assertIsNone(bench.parse_milestone("WARNING: radv is not a conformant Vulkan implementation"))


class Memory(unittest.TestCase):
    def test_smaps_rollup(self):
        text = "7f... [rollup]\nRss: 100 kB\nPss: 60 kB\nPrivate_Clean: 10 kB\nPrivate_Dirty: 20 kB\nSwap: 0 kB\n"
        self.assertEqual(bench.parse_smaps_rollup(text), {"pss": 60, "rss": 100, "uss": 30})

    def test_tree_follows_descendants_and_the_session(self):
        table = {10: (1, 10), 11: (10, 10), 12: (11, 12), 13: (1, 10), 20: (1, 20)}
        self.assertEqual(bench.process_tree(10, table), [10, 11, 12, 13])

    def test_process_table_reads_names_with_spaces(self):
        with tempfile.TemporaryDirectory() as directory:
            entry = pathlib.Path(directory, "42")
            entry.mkdir()
            (entry / "stat").write_text("42 (a (b) c) S 7 42 42 0 -1 0")
            self.assertEqual(bench.process_table(pathlib.Path(directory)), {42: (7, 42)})


class Series(unittest.TestCase):
    def test_median_and_dispersion(self):
        value = bench.summarize([30, 10, 20, 40])
        self.assertEqual((value["median"], value["min"], value["max"]), (25, 10, 40))

    def test_aggregate_adds_the_processes_of_every_run(self):
        usage = {"pss": 10, "rss": 20, "uss": 5}
        runs = [{"milestones": {"window shown": at}, "memory": {"total": usage, "processes": {"app": usage}, "unreadable": []}}
                for at in (100, 300, 200)]
        series = bench.aggregate(runs)
        self.assertEqual(series["milestones"]["window shown"]["median"], 200)
        self.assertEqual(series["memoryKiB"]["app"], usage)
        self.assertEqual([sample["processes"]["app"] for sample in series["memorySamplesKiB"]], [usage] * 3)
        self.assertIn("window shown", bench.table("warm", series))

    def test_defaults_await_the_window_and_the_first_content(self):
        args = bench.parse_arguments(["--program", "x"])
        self.assertEqual(args.until, ["window shown", "page first contentful paint"])


class Baseline(unittest.TestCase):
    limits = {"programBytes": {"value": 1000, "tolerance": 0.10}, "totalPssKiB": {"value": 200, "tolerance": 0.20}}

    def result(self, size, pss):
        memory = {} if pss is None else {"total": {"pss": pss}}
        return {"programBytes": size, "series": {"cold": {"memoryKiB": memory}}}

    def test_figures_within_the_tolerance_pass(self):
        lines, over = bench.compare(self.result(1100, 240), self.limits)
        self.assertFalse(over)
        self.assertEqual(len(lines), 2)

    def test_a_figure_over_its_limit_fails(self):
        for size, pss in ((1101, 200), (1000, 241)):
            self.assertTrue(bench.compare(self.result(size, pss), self.limits)[1])

    def test_a_figure_that_was_not_measured_fails(self):
        self.assertTrue(bench.compare(self.result(1000, None), self.limits)[1])
        self.assertTrue(bench.compare({"programBytes": 1000, "series": {}}, self.limits)[1])

    def test_a_partial_process_tree_fails(self):
        result = self.result(1000, 100)
        result["series"]["cold"]["unreadable"] = ["WebKitWebProcess"]
        self.assertTrue(bench.compare(result, self.limits)[1])

    def test_the_committed_baseline_is_complete(self):
        path = pathlib.Path(__file__).parent / "startup-baseline" / "baseline-linux-x86_64.json"
        baseline = json.loads(path.read_text(encoding="utf-8"))
        self.assertFalse(bench.compare(self.result(baseline["programBytes"]["value"], baseline["totalPssKiB"]["value"]), baseline)[1])


if __name__ == "__main__":
    unittest.main()
