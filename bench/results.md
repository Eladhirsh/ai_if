# Benchmark results

These numbers come from one run of `bench/run_bench.py` on December 17, 2026. The raw answers and counts are in
`bench/results.json`, next to this file.

## Setup

| | |
|---|---|
| Machine | Apple M4 Pro, macOS 27.2.1, plugged in when the run started, awake for every run |
| Ollama | 0.40.16 |
| Small model | `qwen2.5:0.5b` (digest a8b0c5157701) |
| Large model | `qwen2.5:7b` (digest 845dbda0ea48) |
| DuckDB | 2.0.1, with `ai_if` built from this repository |
| Data | 500 Amazon reviews from the test split of `fancyzhx/amazon_polarity`, picked by `scripts/make_sample.sql`: 241 positive, 259 negative |
| Condition | `ai_if(content, 'The review is positive')` |

Every plan ran three times. Before each run the script cleared the cache and unloaded both models, then loaded them
again with one call each that was not timed. Ollama answers faster when it has just seen the same prompt, so without the
unloading a later run would look faster than it is.

Each model call asks for one token. The answer is yes when the probability of yes on that token, read from its log
probabilities, is at least 0.5. So the answer does not depend on which token the model happens to generate.

## Calls and time

| Plan | Small calls | Large calls | Seconds, median (range) | Correct by label |
|---|---|---|---|---|
| `large` | 0 | 500 | 141.6 (140.8 to 145.2) | 470 of 500 (94.0%) |
| `small` | 500 | 0 | 12.5 (12.5 to 12.7) | 440 of 500 (88.0%) |
| `cascade`, target 0.95 | 500 | 83 | 34.8 (34.8 to 35.1) | 458 of 500 (91.6%) |
| `cascade`, target 0.90 | 500 | 91 | 36.9 (36.8 to 37.1) | 459 of 500 (91.8%) |

At the default target of 0.95, the cascade asked the large model about 83 of the 500 rows: the 64 rows that calibrate,
and 19 rows that the small model could not settle. It ran 4.1 times faster than `large`. Most of the remaining time is the
large model's 83 calls. The `small` plan's 500 calls took 12.5 seconds.

## Agreement with the large model

The cascade is meant to give the large model's answer at a lower cost, so its main measure is agreement with `large`.
The labels measure something else: the large model itself disagrees with 30 of them.

| Plan | Rows | Same answer as `large` | Precision | Recall | F1 |
|---|---|---|---|---|---|
| `small`, all rows | 500 | 428 of 500 (85.6%) | 0.751 | 1.000 | 0.858 |
| `cascade` 0.95, all rows | 500 | 478 of 500 (95.6%) | 0.980 | 0.917 | 0.948 |
| `cascade` 0.95, rows the small model decided alone | 417 | 395 of 417 (94.7%) | 0.976 | 0.899 | 0.936 |
| `cascade` 0.90, all rows | 500 | 481 of 500 (96.2%) | 0.985 | 0.926 | 0.955 |
| `cascade` 0.90, rows the small model decided alone | 409 | 390 of 409 (95.4%) | 0.981 | 0.907 | 0.943 |

Precision, recall and F1 treat "positive" as the class and the large model's answer as the truth.

## What the numbers show

- The target is a goal, not a guarantee. At 0.95 the rows the small model decided alone agreed with the large model
  94.7% of the time, a little under the target. All 22 disagreements are among those rows, because the other 83 rows
  got the large model's own answer. The cutoffs are learned from 64 rows, so they carry sampling error.
- The small model says yes too often. Alone, it said yes to all 217 reviews that the large model called positive, and
  to 72 that it called negative. The cascade learned this: it trusts a yes only when the small model's probability of
  yes is at least 0.896, and a no only when it is at most 0.935.
- Those two cutoffs overlap. A probability between 0.896 and 0.935 is trusted as both yes and no, so the cascade asks
  the large model about it. Most of the cascade's errors are false noes: 18 of its 22 disagreements are reviews that the
  large model called positive and the small model scored below 0.896.
- A lower target cost more here, not less. At 0.90 the cutoffs moved to 0.892 and 0.941, the overlap grew, and the
  large model got 91 calls instead of 83. Agreement went up slightly, to 96.2%. This follows from sending overlapping
  rows to the large model, and it may not happen with a small model that is better calibrated.
- Answers did not change between runs. All three rounds of every plan gave the same 500 answers, and the cascade
  learned the same cutoffs each time. The answers come from probabilities, not sampled text, and the same rows calibrate
  each time, so this is expected on one machine. Lesson 13 warns that answers can vary from run to run; other hardware
  and other Ollama versions could change the probabilities, and this benchmark did not test that.
- The cache works. A second run of every query in the same session made 0 model calls and changed 0 answers. Reading
  the answers back from the file in a new session is covered by `test/sql/ai_if_cache_file.test`.

## A condition the small model gets backwards

The cascade only helps where the small model can be trusted, and it checks that for each condition. This was run by
hand in the shell on December 17, 2026, with the same machine, models, Ollama and 500 reviews, starting from an empty
cache, for the condition `'The review is negative'`:

| | Value |
|---|---|
| Small calls | 64 |
| Large calls | 500 |
| Rows the small model decided alone | 0 |
| Cutoffs `lo` and `hi` | none |
| Same answer as the large model alone | 500 of 500 |
| Correct by label | 470 of 500 (94.0%), the same as the large model alone |

On the 64 calibrating rows the small model answered backwards. Of the 26 reviews the large model called not negative,
it gave 25 a probability of yes of 0.5 or more. Of the 38 it called negative, it gave 31 a probability under 0.5. So
no cutoff reached the target on either side, and the cascade sent every row to the large model. It lost no accuracy,
and cost 64 small-model calls more than the large model alone.

## A cheap filter next to ai_if

`ai_if` runs after the other parts of a `WHERE` clause, so the model only sees rows that pass the cheap tests. The
`small` plan was enough to count the calls:

| Filter | Rows that pass the cheap part | Model calls |
|---|---|---|
| `length(content) < 400 AND ai_if(...)` | 256 | 256 |
| `ai_if(...) AND length(content) > 20 * length(title)` | 201 | 201 |

The second filter lists `ai_if` first, and DuckDB still runs the cheap test before it.

## Limits

- One condition, one dataset and 500 rows. Sentiment is an easy task for both models; a harder condition would give the
  small model fewer rows to decide alone.
- One machine, plugged in and awake. This run checked the power source once, at the start; the script now saves it
  for every run. The script refuses to run on battery unless told to, and leaves out the time of any
  run during which the machine slept. A run on December 16 was thrown away because the laptop's lid was closed during
  it.
- The times leave out loading the models.
- This run's `results.json` does not hold the number of calibrating rows or the small model's probabilities. The 64
  follows from the default `ai_if_calibration_rows` and matches the calls: none of the first 64 rows was decided by the
  small model alone, and 83 is 64 plus 19. The script now saves the calibrating rows and the model time of every run.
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
