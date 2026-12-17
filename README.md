# ai_if

A DuckDB extension that adds `ai_if(text, condition)`, a semantic filter answered by language models running on your own
machine through [Ollama](https://ollama.com).

```sql
SELECT count(*)
FROM 'data/reviews_500.parquet'
WHERE length(content) < 400
  AND ai_if(content, 'The review is positive');
```

A model call is the expensive part of such a query, the way a block transfer is in a disk-based database. So `ai_if`
tries to answer each row with as few and as cheap calls as it can. A small model answers first, and a large model only
answers the rows the small one is unsure of. Where to draw that line is learned from the first rows of each query. Every
answer is remembered, so running a query again costs nothing and returns the same rows. On 500 Amazon reviews this
made 100 calls to the large model instead of 500, ran 3.7 times faster, and agreed with the large model on 94.8% of the
rows.

The design is in [PLAN.md](PLAN.md), and the benchmark in [bench/results.md](bench/results.md).

## The ideas it puts to work

| Idea | What the extension does |
|---|---|
| Model calls are the cost unit | Counts every call, per model, and reports them in `ai_if_stats()` |
| Run cheap SQL conditions before the model | Marks `ai_if` so that DuckDB runs it after the other filters, and counts the calls to show it |
| A model cascade, with thresholds learned while the query runs | Small model first, large model only for rows the small model is unsure of, with cutoffs learned from the first rows of each query |
| Bound the risk of trusting the cheaper model | Trusts a side of the cutoffs only when a lower confidence bound on its agreement with the large model meets the target |
| Judge a cheaper plan against the direct one | Reports agreement with the large model alone, and accuracy against the dataset's true labels |
| Store every decision | A decision cache, so reruns make no calls and return the same answers |

## Requirements

- macOS on Apple silicon. Linux builds and passes the tests in CI, but the benchmark was run only on a Mac.
- [Ollama](https://ollama.com) 0.12.11 or later, which returns the log probabilities `ai_if` reads.
- The two default models:

  ```bash
  ollama pull qwen2.5:0.5b
  ollama pull qwen2.5:7b
  ```

- To build: Xcode's command line tools, CMake, Ninja and Python 3.10 or later. The tests need that Python, which is
  newer than the one Apple ships. ccache is optional and makes rebuilds faster.

  ```bash
  brew install cmake ninja ccache python
  ```

## Build and test

```bash
git clone --recurse-submodules https://github.com/Eladhirsh/ai_if.git
cd ai_if
GEN=ninja make
make test
```

The first build compiles all of DuckDB and takes a while. The tests use a mock backend and do not need Ollama. The
benchmark script has its own tests, which need the Python package `duckdb` 2.0.1:

```bash
python bench/test_run_bench.py
```

`./build/release/duckdb` is a DuckDB 2.0.1 shell with the extension already loaded:

```sql
SELECT ai_if('I loved every page.', 'The review is positive');
```

The built extension file is `build/release/extension/ai_if/ai_if.duckdb_extension`. It is not signed, so other DuckDB
2.0.1 programs load it only with unsigned extensions allowed. In Python:

```python
import duckdb  # pip install duckdb==2.0.1

con = duckdb.connect(config={"allow_unsigned_extensions": "true"})
con.execute("LOAD 'build/release/extension/ai_if/ai_if.duckdb_extension'")
```

## Functions

| Name | Returns | What it does |
|---|---|---|
| `ai_if(text, condition)` | BOOLEAN | True when the models say the condition holds for the text. NULL text or condition gives NULL, without a call. |
| `ai_if_prob(text, condition)` | DOUBLE | The small model's probability of yes. Useful for looking at calibration. |
| `ai_if_stats()` | table | One row per condition seen in this session. See below. |
| `ai_if_reset_stats()` | BOOLEAN | Sets the counters back to zero. |
| `ai_if_clear_cache()` | BOOLEAN | Empties the decision cache, in memory and on disk. |

Two more functions exist for the tests, so that they can check how `ai_if` talks to Ollama without running it:
`ai_if_debug_p_yes(reply)` reads the probability of yes from an Ollama reply, and
`ai_if_debug_request(model, text, condition)` shows the request `ai_if` would send.

`ai_if_stats()` has these columns:

| Column | Meaning |
|---|---|
| `condition` | The condition |
| `rows` | Rows that needed an answer |
| `cache_hits` | Rows answered from the cache |
| `small_calls`, `large_calls` | Calls to each model |
| `unreadable` | Answers that were neither yes nor no |
| `calibration_rows` | Rows both models answered to learn the cutoffs |
| `small_decided` | Rows the small model answered alone |
| `lo`, `hi` | The cutoffs from the last query that finished calibrating, or NULL. A later query that does not finish calibrating leaves them as they were. |
| `model_seconds` | Time spent waiting for the models |

## Settings

Change them with `SET`, for example `SET ai_if_mode = 'large';`.

| Setting | Default | Meaning |
|---|---|---|
| `ai_if_mode` | `'cascade'` | `'small'`, `'large'` or `'cascade'` |
| `ai_if_small_model` | `'qwen2.5:0.5b'` | The cheap model |
| `ai_if_large_model` | `'qwen2.5:7b'` | The reference model |
| `ai_if_target` | `0.9` | How often the small model must agree with the large one to be trusted, from 0.5 to 1 |
| `ai_if_confidence` | `0.95` | How sure the cascade must be that the small model meets the target, from 0.5 up to but not including 1. At 0.5 it trusts the plain share of agreement. |
| `ai_if_calibration_rows` | `100` | Rows both models answer before the cutoffs are fixed, at least 10 |
| `ai_if_cache` | `true` | Use the decision cache |
| `ai_if_cache_path` | `'.ai_if_cache.jsonl'` | The cache file |
| `ai_if_url` | `'http://localhost:11434'` | The Ollama server |
| `ai_if_backend` | `'ollama'` | `'ollama'`, or `'mock'` for tests |

## How one call works

`ai_if` sends Ollama a fixed prompt: a system message that asks for exactly one word, yes or no, and a user message
with the condition and the text. It asks for a single token and the ten most likely tokens with their log probabilities.
The probability of yes is the share of yes among the forms of yes and no in that list. The answer is yes when that
share is at least 0.5. If neither word appears, the answer is unreadable and counted in the stats.

DuckDB calls `ai_if` from several threads at once, each with up to 2,048 rows. Each thread sends one request at a time.
Sending more at once did not help: in a test on this laptop with 48 made-up reviews, the large model took 281 ms per
row with one request in flight and 283 ms with eight. These short calls are almost all reading the prompt, which
already keeps the GPU busy.

Ctrl-C and `max_execution_time` stop a query after the model call that is running.

## The cascade

A large model answers better, and a small one answers faster. In `cascade` mode `ai_if` uses both:

1. Both models answer the first 100 rows of a query that have no remembered answer yet, and the large model's answer
   counts.
2. From those pairs, `ai_if` learns two cutoffs for the small model's probability of yes. At `hi` or above the small
   model's yes can be trusted, and at `lo` or below its no can. Trusted means that, with 95% confidence, the small model
   agrees with the large one on at least 90% of the rows on that side, and that there are at least 10 rows there.
   `ai_if` checks this with the lower end of a one-sided Wilson score interval on the share of rows where the two
   models agreed. The fewer rows a side has, the lower that bound, so a side needs more rows to be trusted: with no
   disagreement at all, about 25 at a target of 0.90 and 52 at 0.95.
3. After that the small model answers every row it can be trusted with, and the large model answers the rest.

If the cutoffs overlap, a row between them would be trusted as both yes and no, so it goes to the large model. If
neither side can be trusted, or the small model never answers yes or no, the rest of the query uses only the large
model.

- `SET ai_if_target = 0.95;` asks for more agreement. With the bound, that needs more calibration rows: at 64 the
  cascade could not trust either side, and sent every row to the large model.
- `SET ai_if_calibration_rows = 150;` learns from more rows.
- `SET ai_if_confidence = 0.5;` turns the bound off and trusts the plain share of agreement, as `ai_if` did before.

## The decision cache

Every answer is kept in `.ai_if_cache.jsonl` in the current directory, so running a query again makes no model calls
and returns the same rows. The file holds hashes and probabilities, not your text. An answer is known by the backend,
the model, the prompt version, the condition and the text. A cascade answer is also kept under both models, the target,
the confidence and the calibration size, so a row keeps its answer whatever the other rows in a later query are.

- `SET ai_if_cache_path = 'other.jsonl';` uses another file. `ai_if` refuses a file that does not look like its own.
- `SET ai_if_cache = false;` asks the models every time.
- `SELECT ai_if_clear_cache();` empties the cache. Do this after pulling a new version of a model under the same name,
  because the cache knows models only by name. Other DuckDB programs that are already running keep the answers they
  have loaded, so restart them too.

Each answer is written to the file as soon as it arrives, so a query that is stopped keeps what it already paid for.

## Results

From `bench/run_bench.py` on December 17, 2026: an Apple M4 Pro with macOS 27.2.1, plugged in, Ollama 0.40.16,
`qwen2.5:0.5b` as the small model and `qwen2.5:7b` as the large one. The data is 500 reviews from the test split of
[Amazon review polarity](https://huggingface.co/datasets/fancyzhx/amazon_polarity), 241 positive and 259 negative.
Each plan ran three times, with an empty cache and both models freshly loaded.

| Plan | Large calls | Seconds, median of 3 | Correct by label | Same answer as the large model |
|---|---|---|---|---|
| `large` | 500 | 147.8 | 94.0% | |
| `small` | 0 | 12.6 | 88.0% | 85.6% |
| `cascade`, the defaults: target 0.90, confidence 0.95, 100 calibration rows | 100 | 39.9 | 92.4% | 94.8% |
| `cascade` without the bound: target 0.95, confidence 0.5, 64 calibration rows | 83 | 35.3 | 91.6% | 95.6% |

The `small` and `cascade` plans also made 500 small-model calls each.

- With the defaults, the small model answered 400 rows alone and agreed with the large model on 93.5% of them, above
  the 90% target. Without the bound, it answered 417 rows alone and agreed on 94.7%, under the 95% it aimed for.
- The defaults cost 17 more calls to the large model and 4.6 more seconds than the cascade without the bound, and they
  ask for less agreement. So the cascade with the defaults agreed with the large model on slightly fewer rows, 94.8%
  against 95.6%, but it reached the target it was given.
- Measured against the large model's answers, the cascade with the defaults had a precision of 0.957 and a recall of
  0.922. It dropped 17 of the 217 reviews the large model kept, and kept 9 that it dropped. The small model alone had
  a recall of 1.000 and a precision of 0.751: it kept every one of them, plus 72 more.
- All three runs of every plan gave the same answers, and a rerun from the cache made no calls.
- With `length(content) < 400` next to `ai_if`, only the 256 reviews that passed it reached a model, whichever came
  first in the query.

[bench/results.md](bench/results.md) has the full tables, precision and recall, and how to run it again.

## Demo

[demo/demo.sql](demo/demo.sql) shows the extension at work in a few queries. It needs Ollama and the sample:

```bash
mkdir -p data && ./build/release/duckdb < scripts/make_sample.sql
./build/release/duckdb < demo/demo.sql
```

It runs the large model alone and then the cascade on the 500 reviews, compares them, runs the query again from the
cache, and shows that a cheap filter keeps rows away from the model. It takes about three minutes, most of it the large
model's run.

The cascade looks faster in the demo than in the benchmark: 22 seconds instead of 40. It runs right after the large
model's run, while Ollama still has recent prompts in memory. The benchmark unloads both models before every run, so
[bench/results.md](bench/results.md) has the fair comparison.

## Limitations

- The confidence bound is a strong check, not an exact guarantee. It treats the calibration rows as a random sample,
  but they are the first rows the query reads. And `ai_if` tries many cutoffs and keeps the one that lets the small
  model decide the most rows, which makes the bound a little optimistic. A real guarantee would need calibration rows
  drawn at random and a correction for trying many cutoffs.
- A query with fewer than 100 new rows never finishes calibrating, so it costs a little more than the large model alone.
- Local models only. There are no cloud models and no API keys, and the defaults were chosen to fit a laptop.
- The prompt is fixed. Answers depend on how the condition is worded, and this was not measured.
- Run-to-run variance. With the cache on, a rerun returns the same answers by design. With it off, the answers did not
  change across three runs on this machine, because they come from probabilities rather than sampled text. Other
  hardware, other Ollama versions or a new download of a model could change them, and that was not tested.
- A small model can be wrong in a way the cascade detects but cannot fix. The benchmark also ran for "The review is
  negative" on the same 500 reviews. `qwen2.5:0.5b` gave almost the same answers as for "The review is positive", 449
  of 500, so it agreed with the large model on only 10.6% of them. Both cascades learned no cutoffs in any round and
  sent every row to the large model. They agreed with it on all 500 rows, at the cost of the small model's calibrating
  calls: about 2 seconds over the large model alone. Which conditions a small model handles has to be measured, and
  `ai_if_stats()` shows it: `small_decided` stays at 0 and `lo` and `hi` stay NULL.
- Two conditions, one dataset and 500 rows were measured in the benchmark, and both conditions are about sentiment.
  `python bench/run_bench.py --condition '...'` measures another.
- The cache knows a model by its name. After a model is updated under the same name, clear the cache.

## Related work

- LOTUS, from "Semantic Operators: A Declarative Model for Rich, AI-based Data Processing" by Liana Patel, Siddharth
  Jha, Melissa Pan, Harshit Gupta, Parth Asawa, Carlos Guestrin and Matei Zaharia
  ([arXiv 2407.11418](https://arxiv.org/abs/2407.11418)), defines semantic operators such as `sem_filter`, the
  operator that `ai_if` implements.
- Other DuckDB extensions call language models from SQL and do much more than this one:
  [flock](https://github.com/dais-labo/flock) ("Beyond Quacking: Deep Integration of Language Models and RAG into
  DuckDB"), [openprompt](https://github.com/Query-farm/openprompt), and
  [semantic_duck](https://duckdb.org/community_extensions/extensions/semantic_duck.html) (Skein). `ai_if` does not
  compete with them on features. It is a small, readable implementation of one operator, with a measured cascade and a
  decision cache. Its functions are named `ai_if*` so that they do not collide with theirs.

None of the results above come from these papers or systems; every number was measured in this repository.

## License

MIT, as in the DuckDB extension template. See [LICENSE](LICENSE).
