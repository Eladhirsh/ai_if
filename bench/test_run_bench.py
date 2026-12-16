"""Tests for run_bench.py. They use the mock backend, so they need no Ollama.

python bench/test_run_bench.py
"""

import tempfile
import unittest
from pathlib import Path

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


class MockRuns(unittest.TestCase):
    """12 clear yes, 12 clear no, then one confident mistake and one unsure row of the small model."""

    texts = [f"[small=0.9] [large=yes] {i}" for i in range(12)] + [f"[small=0.1] [large=no] {i}" for i in range(12)]
    texts += ["[small=0.95] [large=no]", "[small=0.5] [large=yes]"]

    def run_mode(self, mode, **settings):
        with tempfile.TemporaryDirectory() as folder:
            rows = [(1, "title", text) for text in self.texts]
            return run_bench.run_once(
                rows, mode, Path(folder), backend="mock", settings={"ai_if_calibration_rows": 24, **settings}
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

    def test_a_rerun_makes_no_calls(self):
        run = self.run_mode("cascade")
        self.assertEqual(run["rerun_calls"], 0)
        self.assertEqual(run["rerun_changed"], 0)


class FilterOrder(unittest.TestCase):
    def test_only_rows_that_pass_the_cheap_filter_are_asked(self):
        rows = [(1, "t", "great " + "x" * n) for n in (10, 100, 500, 900)]
        with tempfile.TemporaryDirectory() as folder:
            for check in run_bench.filter_order(rows, Path(folder), backend="mock"):
                self.assertEqual(check["calls"], check["rows_passing"], check["filter"])
                self.assertLess(check["calls"], len(rows))


if __name__ == "__main__":
    unittest.main()
