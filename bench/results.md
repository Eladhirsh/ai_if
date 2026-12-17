# Benchmark results

These numbers come from one run of `bench/run_bench.py` on December 17, 2026, except in the sections on choosing the
defaults and on a condition the small model gets backwards, which say where theirs come from. The raw answers and counts
of the benchmark are in `bench/results.json`, next to this file.

## Setup

| | |
|---|---|
| Machine | Apple M4 Pro, macOS 27.2.1, plugged in and awake for every run |
| Ollama | 0.40.16 |
| Small model | `qwen2.5:0.5b` (digest a8b0c5157701) |
| Large model | `qwen2.5:7b` (digest 845dbda0ea48) |
| DuckDB | 2.0.1, with `ai_if` built from this repository |
| Data | 500 Amazon reviews from the test split of `fancyzhx/amazon_polarity`, picked by `scripts/make_sample.sql`: 241 positive, 259 negative |
| Condition | `ai_if(content, 'The review is positive')`, and `'The review is negative'` in its own section below |

Every plan ran three times. Before each run the script cleared the cache and unloaded both models, then loaded them
again with one call each that was not timed. Ollama answers faster when it has just seen the same prompt, so without the
unloading a later run would look faster than it is.

Each model call asks for one token. The answer is yes when the probability of yes on that token, read from its log
probabilities, is at least 0.5. So the answer does not depend on which token the model happens to generate.

## Calls and time

Two cascades ran. The first has the extension's defaults: a side of the cutoffs is trusted only when a 95% lower
confidence bound on its agreement with the large model reaches 0.90. The second is the cascade as it was before the
bound: the plain share of agreement had to reach 0.95, on 64 calibration rows.

| Plan | Small calls | Large calls | Seconds, median (range) | Correct by label |
|---|---|---|---|---|
| `large` | 0 | 500 | 147.8 (141.1 to 149.8) | 470 of 500 (94.0%) |
| `small` | 500 | 0 | 12.6 (12.6 to 12.7) | 440 of 500 (88.0%) |
| `cascade`, the defaults | 500 | 100 | 39.9 (39.3 to 41.1) | 462 of 500 (92.4%) |
| `cascade` without the bound | 500 | 83 | 35.3 (35.2 to 36.9) | 458 of 500 (91.6%) |

With the defaults, the cascade asked the large model only about the 100 rows that calibrate. It ran 3.7 times faster
than `large`, and most of its time is those 100 calls. Without the bound it asked about 83 rows: 64 that calibrate, and
19 that the small model could not settle.

## Agreement with the large model

The cascade is meant to give the large model's answer at a lower cost, so its main measure is agreement with `large`.
The labels measure something else: the large model itself disagrees with 30 of them.

| Plan | Rows | Same answer as `large` | Precision | Recall | F1 |
|---|---|---|---|---|---|
| `small`, all rows | 500 | 428 of 500 (85.6%) | 0.751 | 1.000 | 0.858 |
| `cascade`, the defaults, all rows | 500 | 474 of 500 (94.8%) | 0.957 | 0.922 | 0.939 |
| `cascade`, the defaults, rows the small model decided alone | 400 | 374 of 400 (93.5%) | 0.944 | 0.900 | 0.922 |
| `cascade` without the bound, all rows | 500 | 478 of 500 (95.6%) | 0.980 | 0.917 | 0.948 |
| `cascade` without the bound, rows the small model decided alone | 417 | 395 of 417 (94.7%) | 0.976 | 0.899 | 0.936 |

Precision, recall and F1 treat "positive" as the class and the large model's answer as the truth.

## What the numbers show

- With the bound, the target was met. The rows the small model decided alone agreed with the large model 93.5% of the
  time, against a target of 90%. Without the bound they agreed 94.7% of the time, against a target of 95%, which they
  missed. All disagreements are among those rows, because the calibrating rows got the large model's own answer.
- The defaults cost a little more and agree a little less. They made 17 more calls to the large model and took 4.6
  more seconds, and agreed with the large model on 474 rows instead of 478. That is the price of a lower target that
  holds, against a higher one that did not.
- The small model says yes too often. Alone, it said yes to all 217 reviews that the large model called positive, and
  to 72 that it called negative. With the defaults the two cutoffs met at 0.894: the small model's yes was trusted at
  that probability of yes or above, and its no at or below it. Only a row at exactly 0.894 would go to the large model,
  so the small model decided every row after the first 100. Of its 26 disagreements, 17 were reviews the large model
  called positive and 9 were reviews it called negative.
- Without the bound the cutoffs were 0.935 for no and 0.896 for yes. They overlap, so a probability between them goes
  to the large model. 18 of that cascade's 22 disagreements are reviews that the large model called positive.
- Answers did not change between runs. All three rounds of every plan gave the same 500 answers, and each cascade
  learned the same cutoffs each time. The answers come from probabilities, not sampled text, and the same rows calibrate
  each time, so this is expected on one machine. Answers from language models can vary from run to run; other hardware
  and other Ollama versions could change the probabilities, and this benchmark did not test that.
- The cache works. A second run of every query in the same session made 0 model calls and changed 0 answers. Reading
  the answers back from the file in a new session is covered by `test/sql/ai_if_cache_file.test`.

## Choosing the defaults

Before the defaults were chosen, five settings ran once each on the same 500 reviews, machine and models, plugged in,
with an empty cache and both models unloaded first. They come from a short script that calls `run_once` from
`bench/run_bench.py`, not from the benchmark itself, so each has one run rather than three.

| Target | Confidence | Calibration rows | Large calls | Decided by the small model alone | Same answer as `large` on those | Seconds |
|---|---|---|---|---|---|---|
| 0.95 | 0.5, no bound | 64 | 83 | 417 | 395 of 417 (94.7%) | 34.9 |
| 0.95 | 0.95 | 64 | 500 | 0 | - | 143.0 |
| 0.95 | 0.95 | 150 | 349 | 151 | 151 of 151 (100%) | 110.0 |
| 0.90 | 0.95 | 150 | 150 | 350 | 327 of 350 (93.4%) | 52.8 |
| 0.90 | 0.95 | 100 | 100 | 400 | 374 of 400 (93.5%) | 40.2 |

At a target of 0.95, the bound needs many calibration rows. With 64, neither side could be trusted, so every row went
to the large model. With 150, only the small model's confident no was trusted. A target of 0.90 with 100 calibration
rows met its target and cost the fewest calls of the settings that did, so it became the default. With no disagreement
at all, the bound lets a side be trusted from about 25 rows at a target of 0.90 and 52 at 0.95.

The bound is the lower end of a one-sided Wilson score interval. It treats the calibration rows as a random sample, but
they are the first rows the query reads, and the cascade tries many cutoffs and keeps the best one. So it is a strong
check, not an exact guarantee.

## A condition the small model gets backwards

The cascade only helps where the small model can be trusted, and it checks that for each condition. The same benchmark
ran for `ai_if(content, 'The review is negative')`:

```bash
python bench/run_bench.py --condition 'The review is negative' --output bench/results_negative.json
```

It used the same machine, models, Ollama and 500 reviews, on December 17, 2026, and its raw answers and counts are in
`bench/results_negative.json`. The laptop was unplugged after the second round, so the third ran on battery. Its answers
and calls were the same as in the other two, but its times are left out: the seconds below are the average of the two
plugged-in rounds. The script scores by label only the condition it was built for, so the scores against the labels
below come from `results_negative.json`, reading a label of 0 as negative.

| Plan | Small calls | Large calls | Seconds, average of 2 (range) | Correct by label | Same answer as `large` |
|---|---|---|---|---|---|
| `large` | 0 | 500 | 141.5 (140.2 to 142.7) | 470 of 500 (94.0%) | |
| `small` | 500 | 0 | 12.8 (12.7 to 12.9) | 59 of 500 (11.8%) | 53 of 500 (10.6%) |
| `cascade`, the defaults | 100 | 500 | 143.5 (140.7 to 146.4) | 470 of 500 (94.0%) | 500 of 500 (100%) |
| `cascade` without the bound | 64 | 500 | 143.9 (143.1 to 144.8) | 470 of 500 (94.0%) | 500 of 500 (100%) |

- The small model does not read the condition. Its answers for "The review is negative" are the same as its answers
  for "The review is positive" on 449 of the 500 reviews. So it says yes to most positive reviews whichever is asked,
  and gets this condition backwards: it agrees with the large model on 10.6% of the reviews, and with the labels on
  11.8%.
- Both cascades saw this while calibrating. Neither learned a cutoff on either side, in any of the three rounds, so
  every row went to the large model and every answer is the large model's own.
- They lost no accuracy, and cost only the calibrating calls to the small model: 100 with the defaults and 64 without
  the bound. That is about 2 seconds over the large model alone, within the spread between rounds.
- All three rounds of every plan gave the same 500 answers, a rerun from the cache made no calls, and the filter check
  gave the same counts as for the other condition: 256 and 201 calls.

## A cheap filter next to ai_if

`ai_if` runs after the other parts of a `WHERE` clause, so the model only sees rows that pass the cheap tests. The
`small` plan was enough to count the calls:

| Filter | Rows that pass the cheap part | Model calls |
|---|---|---|
| `length(content) < 400 AND ai_if(...)` | 256 | 256 |
| `ai_if(...) AND length(content) > 20 * length(title)` | 201 | 201 |

The second filter lists `ai_if` first, and DuckDB still runs the cheap test before it.

## Limits

- Two conditions, both about sentiment, one dataset and 500 rows. The small model handled one well and the other not
  at all; other conditions have to be measured.
- One machine, plugged in and awake. The script saves the power source with every run, refuses to start on battery
  unless told to, and leaves out the time of any run during which the machine slept. It does not leave out a run that
  went on battery after the start: the third round for the negative condition did, and its times were left out by
  hand. A run on December 16 was thrown
  away because the laptop's lid was closed during it.
- The times leave out loading the models.
- `results.json` does not hold the small model's probabilities, only its answers.
- The labels come from star ratings: 1 and 2 stars are negative, 4 and 5 positive.

## How to run it again

```bash
pip install duckdb==2.0.1
GEN=ninja make
mkdir -p data && ./build/release/duckdb < scripts/make_sample.sql
ollama pull qwen2.5:0.5b && ollama pull qwen2.5:7b
python bench/run_bench.py
```

`python bench/run_bench.py --backend mock` tries the script out in a second, without Ollama.

`python bench/run_bench.py --condition 'The review is negative' --output other.json` asks about another condition and
leaves `results.json` alone. The labels say only whether a review is positive, so for any other condition the table
has no score by label.
