"""Tests for run_bench.py. They use the mock backend, so they need no Ollama.

python bench/test_run_bench.py
"""

import tempfile
import unittest
from pathlib import Path

import duckdb
import run_bench


class Scores(unittest.TestCase):
    def test_agreement_counts_the_positive_class(self):
        reference = [True, True, True, False, False]
        answers = [True, True, False, True, False]
        score = run_bench.agreement(answers, reference)
        self.assertEqual((score["same"], score["rows"]), (3, 5))
        self.assertAlmostEqual(score["precision"], 2 / 3)
        self.assertAlmostEqual(score["recall"], 2 / 3)
        self.assertAlmostEqual(score["f1"], 2 / 3)

    def test_a_missing_answer_is_neither_right_nor_a_yes(self):
        score = run_bench.agreement([None, True], [True, True])
        self.assertEqual(score["same"], 1)
        self.assertEqual(score["precision"], 1)
        self.assertEqual(score["recall"], 0.5)

    def test_no_yes_at_all_has_no_precision(self):
        score = run_bench.agreement([False], [False])
        self.assertEqual(score["same"], 1)
        self.assertIsNone(score["precision"])
        self.assertIsNone(score["f1"])


class Conditions(unittest.TestCase):
    def test_a_run_slept_when_the_wall_clock_ran_ahead(self):
        self.assertFalse(run_bench.slept(wall_seconds=100.5, awake_seconds=100.0))
        self.assertTrue(run_bench.slept(wall_seconds=160.0, awake_seconds=100.0))

    def test_the_power_source_is_read_from_pmset(self):
        self.assertEqual(run_bench.power_source("Now drawing from 'AC Power'\n -InternalBattery-0"), "AC Power")
        self.assertEqual(run_bench.power_source("Now drawing from 'Battery Power'\n"), "Battery Power")
        self.assertIsNone(run_bench.power_source(""))

    def test_without_pmset_the_power_source_is_unknown(self):
        original = run_bench.subprocess.run

        def missing(*args, **kwargs):
            raise FileNotFoundError("pmset")

        run_bench.subprocess.run = missing
        try:
            self.assertIsNone(run_bench.read_power_source())
        finally:
            run_bench.subprocess.run = original

    def test_a_round_that_slept_has_no_time(self):
        rounds = [
            {"seconds": 10.0, "slept": False},
            {"seconds": 90.0, "slept": True},
            {"seconds": 12.0, "slept": False},
        ]
        self.assertEqual(run_bench.timing(rounds), "11.0 (10.0 to 12.0), 1 round left out: slept")
        self.assertEqual(run_bench.timing(rounds[1:2]), "-, 1 round left out: slept")

    def test_a_round_on_battery_at_either_end_has_no_time(self):
        rounds = [
            {"seconds": 10.0, "slept": False, "power_at_start": "AC Power", "power": "AC Power"},
            {"seconds": 90.0, "slept": False, "power_at_start": "AC Power", "power": "Battery Power"},
            {"seconds": 80.0, "slept": False, "power_at_start": "Battery Power", "power": "AC Power"},
            {"seconds": 12.0, "slept": False, "power_at_start": "AC Power", "power": "AC Power"},
        ]
        self.assertEqual(run_bench.timing(rounds), "11.0 (10.0 to 12.0), 2 rounds left out: on battery")

    def test_rounds_left_out_for_both_reasons_are_counted_apart(self):
        rounds = [
            {"seconds": 10.0, "slept": False, "power": "AC Power"},
            {"seconds": 90.0, "slept": True, "power": "AC Power"},
            {"seconds": 80.0, "slept": False, "power": "Battery Power"},
        ]
        self.assertEqual(run_bench.timing(rounds), "10.0 (10.0 to 10.0), 2 rounds left out: 1 slept, 1 on battery")

    def test_battery_rounds_keep_their_time_when_battery_was_allowed(self):
        rounds = [{"seconds": 10.0, "slept": False, "power": "Battery Power"}]
        self.assertEqual(run_bench.timing(rounds, allow_battery=True), "10.0 (10.0 to 10.0)")


class MockRuns(unittest.TestCase):
    """12 clear yes, 12 clear no, then one confident mistake and one unsure row of the small model."""

    texts = [f"[small=0.9] [large=yes] {i}" for i in range(12)] + [f"[small=0.1] [large=no] {i}" for i in range(12)]
    texts += ["[small=0.95] [large=no]", "[small=0.5] [large=yes]"]

    def run_mode(self, mode, condition=run_bench.CONDITION, **settings):
        # The plain share of agreement, since 12 rows a side are too few for the confidence bound
        plain = {"ai_if_calibration_rows": 24, "ai_if_target": 0.95, "ai_if_confidence": 0.5}
        with tempfile.TemporaryDirectory() as folder:
            rows = [(1, "title", text) for text in self.texts]
            return run_bench.run_once(
                rows, mode, Path(folder), backend="mock", settings={**plain, **settings}, condition=condition
            )

    def test_large_asks_about_every_row(self):
        run = self.run_mode("large")
        self.assertEqual((run["small_calls"], run["large_calls"]), (0, 26))
        self.assertEqual(run["answers"], [True] * 12 + [False] * 13 + [True])

    def test_rows_that_the_small_model_decided_are_found(self):
        run = self.run_mode("cascade")
        self.assertEqual((run["small_calls"], run["large_calls"]), (26, 25))
        self.assertEqual([i for i, alone in enumerate(run["small_decided"]) if alone], [24])
        self.assertTrue(run["answers"][24])
        self.assertEqual((run["lo"], run["hi"]), (0.1, 0.9))
        self.assertEqual(run["calibration_rows"], 24)
        self.assertGreaterEqual(run["model_seconds"], 0)
        self.assertIn("power", run)
        self.assertIn("power_at_start", run)

    def test_a_rerun_makes_no_calls(self):
        run = self.run_mode("cascade")
        self.assertEqual(run["rerun_calls"], 0)
        self.assertEqual(run["rerun_changed"], 0)
        self.assertFalse(run["slept"])


class ChosenCondition(unittest.TestCase):
    """The benchmark can ask about any condition, an apostrophe included."""

    condition = "The reviewer's tone is calm"

    def test_a_run_asks_about_the_condition_it_is_given(self):
        run = MockRuns.run_mode(MockRuns(), "cascade", condition=self.condition)
        self.assertEqual((run["small_calls"], run["large_calls"]), (26, 25))
        self.assertEqual([i for i, alone in enumerate(run["small_decided"]) if alone], [24])

    def test_the_filter_check_asks_about_the_condition_it_is_given(self):
        rows = [(1, "t", "great " + "x" * n) for n in (10, 100, 500, 900)]
        with tempfile.TemporaryDirectory() as folder:
            checks = run_bench.filter_order(rows, Path(folder), backend="mock", condition=self.condition)
        self.assertEqual([check["calls"] for check in checks], [check["rows_passing"] for check in checks])

    def test_without_labels_for_the_condition_no_score_by_label_is_given(self):
        run = MockRuns.run_mode(MockRuns(), "large", condition=self.condition)
        table = run_bench.summarize({"large": [run]}, None).splitlines()
        self.assertEqual(table[2].split(" | ")[-1], "- |")

    def test_the_flag_sets_the_condition(self):
        self.assertEqual(run_bench.parse_arguments([]).condition, "The review is positive")
        self.assertEqual(run_bench.parse_arguments(["--condition", self.condition]).condition, self.condition)


class Plans(unittest.TestCase):
    def test_the_default_plan_has_the_extension_defaults(self):
        mode, settings = run_bench.PLANS[run_bench.DEFAULT_PLAN]
        self.assertEqual(mode, "cascade")
        self.assertEqual(set(settings), {"ai_if_target", "ai_if_confidence", "ai_if_calibration_rows"})
        connection = duckdb.connect(config={"allow_unsigned_extensions": "true"})
        connection.execute(f"LOAD '{run_bench.EXTENSION}'")
        for name, value in settings.items():
            self.assertEqual(connection.execute(f"SELECT current_setting('{name}')").fetchone()[0], value, name)

    def test_the_plan_without_the_bound_has_the_old_defaults(self):
        mode, settings = run_bench.PLANS["cascade, no bound"]
        self.assertEqual(mode, "cascade")
        self.assertEqual(settings, {"ai_if_target": 0.95, "ai_if_confidence": 0.5, "ai_if_calibration_rows": 64})


class CacheKeys(unittest.TestCase):
    def test_keys_that_do_not_match_the_extension_stop_the_benchmark(self):
        with tempfile.TemporaryDirectory() as folder:
            original = run_bench.model_key
            run_bench.model_key = lambda *parts: "not a key"
            try:
                with self.assertRaises(RuntimeError):
                    MockRuns.run_mode(MockRuns(), "cascade")
            finally:
                run_bench.model_key = original


class FilterOrder(unittest.TestCase):
    def test_only_rows_that_pass_the_cheap_filter_are_asked(self):
        rows = [(1, "t", "great " + "x" * n) for n in (10, 100, 500, 900)]
        with tempfile.TemporaryDirectory() as folder:
            for check in run_bench.filter_order(rows, Path(folder), backend="mock"):
                self.assertEqual(check["calls"], check["rows_passing"], check["filter"])
                self.assertLess(check["calls"], len(rows))


if __name__ == "__main__":
    unittest.main()
