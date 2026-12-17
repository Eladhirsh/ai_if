# Game plan: an adaptive AI_IF operator for DuckDB

## What we are building

A DuckDB extension written in C++ that adds a semantic filter to SQL:

```sql
SELECT count(*)
FROM 'data/reviews_500.parquet'
WHERE length(content) < 400
  AND ai_if(content, 'The review is positive');
```

`ai_if(text, condition)` sends the text and the condition to a local language model through Ollama and returns TRUE when the model says yes. It is the operator COMS W4111 Lesson 13 calls AI_IF (BigQuery's AI.IF, Snowflake's AI_FILTER, LOTUS's sem_filter).

The point of the project is the adaptive part. A model call is the expensive unit of work, the way a block transfer is in Lesson 7, so the extension tries to answer each row with as few and as cheap calls as it can, while staying close to the answer the large model alone would give.

The deliverable is a public GitHub repo, a short benchmark table, and a demo query for a short screen recording.

## Where this sits in the lesson

| Lesson 13 idea | What the extension does |
|---|---|
| Model calls are the cost unit | Counts every call, per model, and reports them in `ai_if_stats()` |
| Run cheap SQL conditions before AI_IF | Marks `ai_if` so DuckDB runs it after the other filters, and measures it with call counts |
| Model cascade, with thresholds learned while the query runs (Snowflake AISQL, SAGE) | Small model first, large model only for rows the small model is unsure of, with the cutoffs learned on a calibration sample inside each query |
| Judge a cheaper plan against the direct plan (OptiSQ, Semantic Views) | Reports agreement with the large-model-only plan, plus accuracy against the dataset's true labels |
| Store every decision (DecideSQL, Same Query Different Answer) | A decision cache keyed by model, prompt version, condition and text hash, so reruns make no calls and return the same answer |

Existing DuckDB extensions already call LLMs from SQL: flock (`llm_filter`), open_prompt, and semantic_duck (Skein). This project does not compete with them on features. Its contribution is a small, readable implementation of one operator with a measured adaptive cascade and decision cache. Name the functions `ai_if*` so they never collide with flock or Skein's `llm_*` functions.

## Fixed decisions

- **Language and build:** C++, from DuckDB's official `extension-template` repo. Extension name `ai_if`.
- **Model server:** Ollama on the laptop, at `http://localhost:11434`. No API keys, no cloud calls.
- **Data:** Amazon review polarity from Hugging Face (`fancyzhx/amazon_polarity`, test split, columns `label` with 0 negative and 1 positive, `title`, `content`). Read once with DuckDB's `hf://` support and saved as a small local Parquet sample.
- **Test condition:** `'The review is positive'`, scored against `label = 1`.
- **HTTP and JSON:** use the copies DuckDB already bundles. cpp-httplib is in `duckdb/third_party/httplib` (add that include directory in `CMakeLists.txt`, as the open_prompt extension does), and yyjson is in `duckdb/third_party/yyjson` (namespace `duckdb_yyjson`). Plain HTTP to localhost needs no OpenSSL, so remove the template's OpenSSL dependency from `vcpkg.json` and `CMakeLists.txt`.
- **Testing without a model:** a `mock` backend selected with a setting, so the sqllogictests and the template's GitHub Actions CI pass without Ollama. The mock reads markers written into the test text, so tests control exactly what each model "says": `[small=0.83]` sets the small model's probability of yes and `[large=yes]` or `[large=no]` sets the large model's answer. `[small=unreadable]` and `[large=unreadable]` give an answer that is neither, `[error]` makes the call fail, and `[slow]` makes it take 10 milliseconds. Text with no marker falls back to a keyword rule (yes if it contains a word from a short positive list). This makes the cascade's calibration and routing testable row by row.

## SQL surface

| Name | Kind | Purpose |
|---|---|---|
| `ai_if(text, condition)` | scalar, BOOLEAN | The operator. Mode and models come from settings. |
| `ai_if_prob(text, condition)` | scalar, DOUBLE | The small model's probability of yes. Useful for the demo and for debugging calibration. |
| `ai_if_stats()` | table function | One row per condition seen in this session: rows that needed an answer, cache hits, small calls, large calls, unreadable answers, calibration rows, rows the small model decided alone, the learned cutoffs `lo` and `hi`, seconds spent in model calls. |
| `ai_if_reset_stats()` | scalar, BOOLEAN | Clears the counters. |
| `ai_if_clear_cache()` | scalar, BOOLEAN | Empties the decision cache, in memory and on disk. |

Settings, registered as extension options and changed with `SET`:

| Setting | Default | Meaning |
|---|---|---|
| `ai_if_backend` | `'ollama'` | `'ollama'` or `'mock'` |
| `ai_if_url` | `'http://localhost:11434'` | Ollama address |
| `ai_if_mode` | `'cascade'` | `'small'`, `'large'` or `'cascade'` |
| `ai_if_small_model` | `'qwen2.5:0.5b'` | Cheap model |
| `ai_if_large_model` | `'qwen2.5:7b'` | Reference model |
| `ai_if_target` | `0.9` | Required agreement with the large model, on the rows the small model is trusted to answer |
| `ai_if_confidence` | `0.95` | How sure the cascade must be that a side meets the target. 0.5 uses the plain share of agreement. |
| `ai_if_calibration_rows` | `100` | Rows labeled by both models before thresholds are fixed |
| `ai_if_cache` | `true` | Use the decision cache |
| `ai_if_cache_path` | `'.ai_if_cache.jsonl'` | Where decisions persist between sessions |

## How one call works

1. **Prompt.** A fixed template, versioned with a constant (`PROMPT_VERSION = 1`) that goes into the cache key:
   - system: `Answer with exactly one word: yes or no.`
   - user: `Condition: {condition}\nText: {text}\nDoes the condition hold for the text?`
2. **Request.** `POST /api/chat` with `stream: false`, `think: false`, `truncate: false`, `options: {temperature: 0, num_predict: 1}`, `logprobs: true`, `top_logprobs: 10`. Ollama returns log probabilities since v0.12.11 and allows `top_logprobs` from 0 to 20.
3. **Probability of yes.** From the first generated token's `top_logprobs`, sum `exp(logprob)` over tokens that match `yes` after trimming spaces and ignoring case, and the same for `no`. Then `p_yes = yes / (yes + no)`. If neither appears, the answer is unreadable, and is counted in the stats. In the cascade, an unreadable small answer sends the row to the large model. In `small` mode it returns NULL, so that mode never calls the large model. An unreadable large answer returns NULL. (The generated text is no help: with one generated token it is the top token, which was already checked.)
4. **Decision.** `answer = p_yes >= 0.5`.

How the function is declared to DuckDB:
- **It can fail.** `ai_if` and `ai_if_prob` call `SetFallible()`, so a timeout is a normal error and not an internal one.
- **Volatile** (`VOLATILE`). With any other setting DuckDB answers constant calls while it plans the query, so `EXPLAIN` calls the model and a failing call is tried up to five times. The cost is that DuckDB does not share the same call written twice in a query. The decision cache does that instead.
- **Runs last.** `ai_if` wraps itself in DuckDB's `ExpressionBarrier`, so neighboring filters run first whatever order the user wrote. If this does not work from an extension, document the limit in the README: write cheap conditions first.

## The adaptive cascade

For each condition in a query, keep one shared state object, protected by a mutex, because DuckDB calls a scalar function from several threads at once, each with its own chunk of up to 2,048 rows. A `ClientContextState` registered on the connection fits well: it has query begin and end hooks for resetting per-query state.

**Phase A, calibration.** Until `ai_if_calibration_rows` rows have been labeled, every row without a remembered answer goes to both models. The large model's answer is the row's answer, so these rows are never wrong relative to the reference. Store `(p_small, large_answer)` for each. A row that either model could not judge is not stored. After as many of those as `ai_if_calibration_rows`, calibration ends with the pairs there are, so a small model that never says yes or no is given up. With several threads, a few rows that are under way when the last one arrives also go to both models.

**Phase B, fixing the thresholds.** Sort the calibration pairs by `p_small`.
- `hi` is the smallest cutoff such that, among calibration rows with `p_small >= hi`, the lower confidence bound on the share where the large model said yes is at least `ai_if_target`, with at least 10 such rows.
- `lo` is the largest cutoff such that, among rows with `p_small <= lo`, the lower confidence bound on the share where the large model said no is at least `ai_if_target`, with at least 10 such rows.
- The bound is the lower end of a one-sided Wilson score interval at `ai_if_confidence`. At 0.5 it is the plain share.
- If a side lacks support, that side never trusts the small model.
- If `hi <= lo`, the two sides overlap. Rows with `p_small` from `hi` to `lo` go to the large model.

**Phase C, routing.** If neither side has a cutoff, every later row goes straight to the large model. Otherwise ask the small model first. If `p_small >= hi`, answer yes. If `p_small <= lo`, answer no. Otherwise, or when both hold, ask the large model.

**The confidence bound, and its limit, to state in the README.** Phase B first used the plain share of agreement, and the benchmark showed why that is not enough: the rows the small model decided alone agreed with the large model 94.7% of the time, under the 95% target. The stretch goal of a Wilson lower bound at 95% confidence is now in place, and on by default. At target 0.95 a side needs 52 rows in perfect agreement, more than a balanced sample of 64 gives, so the defaults are a target of 0.90 and 100 calibration rows, where a side needs 25. Measured, that met its target at 93.5%. The bound is still not a guarantee: the calibration rows are the first rows the query reads, not a random sample, and picking the best of many cutoffs makes it a little optimistic. The lesson's systems (SUPG, BARGAIN, OptiSQ's certificates) are built to give real guarantees.

What a query learns also belongs to its settings. If another connection changes a global setting while the query runs, the rest of the query calibrates again.

## The decision cache

- Two kinds of entry, both keyed by SHA-256 over length-prefixed parts:
  - model answer: backend, model, `PROMPT_VERSION`, condition, text. Value: `p_yes`, or null for an unreadable answer. The answer follows from it.
  - final cascade answer: backend, both models, target, confidence, calibration rows, `PROMPT_VERSION`, condition, text. Value: `p_yes` of 1 or 0, or null if there was no answer.
- The backend is in the key so mock answers can never be served as real ones. Each test uses its own temporary cache path.
- The final cascade answer is cached because cutoffs are learned per query. Without it, the same row could get a different answer under another filter or thread order.
- In memory: a hash map behind a mutex, shared by all connections to the database. On disk: an append-only JSONL file at `ai_if_cache_path`, loaded on first use. Each answer is written as soon as it arrives, so an interrupted query keeps what it paid for.
- Whether the file can be used is checked before the first model call. A file with other contents is refused, both when it is loaded and before `ai_if_clear_cache()` empties it.
- If two threads ask the same question at the same time, both calls are made and the first answer is kept for both.
- Do not write to DuckDB tables from inside the scalar function.
- A rerun of the same query makes zero model calls and returns the same rows, which addresses run-to-run variance (unit 9).

## Requests, errors and cancellation

Requests go out one at a time per DuckDB thread. Sending several at once was measured on this laptop and did not help: the 7B model took 281 ms per row with 1 request in flight and 283 ms with 8, with `OLLAMA_NUM_PARALLEL=8`. These calls are almost all prompt reading, which already fills the GPU. The README reports this measurement.

- Check for a DuckDB interrupt before every request, so Ctrl-C and `max_execution_time` work inside a chunk. All 500 sample rows arrive as one chunk.
- Set a request timeout. Timeouts and HTTP errors raise a clear DuckDB error that names the model and URL.
- NULL text or NULL condition returns NULL without a model call.
- A text too long for the model's context raises an error. By default Ollama would cut it and answer from the rest.
- Never hold the shared state mutex during a model call.

## File layout

```
src/ai_if_extension.cpp   registers functions and settings
src/ai_if_settings.cpp    the settings: defaults, checks, reading them
src/ai_if_function.cpp    per-chunk flow: NULLs, cache, routing
src/model_backend.cpp     chooses the backend, and holds the mock
src/ollama_backend.cpp    Ollama client and probability parsing
src/cascade.cpp           threshold selection and routing, no I/O
src/decision_cache.cpp    memory map and JSONL file, ai_if_clear_cache
src/session_state.cpp     counters, ai_if_stats, and per-query calibration
```

## Working method: test-driven, with gstack

Every feature goes red, green, refactor:

1. **Red.** Write the sqllogictest first, in `test/sql/`, using the mock backend. Run it and show it failing for the right reason.
2. **Green.** Write the least code that makes it pass.
3. **Refactor.** Clean up with all tests still green, then commit.

Pure logic that SQL cannot reach easily (probability parsing from Ollama's JSON, threshold selection) gets its own small C++ functions with focused tests, exposed through the mock backend or a debug SQL function such as `ai_if_debug_thresholds(...)` or `ai_if_debug_p_yes(reply)`.

gstack skills used along the way:
- `/plan-eng-review` once, on `PLAN.md`, before Phase 1, to lock the architecture.
- `/investigate` when a bug or a failing build is not obvious.
- `/review` at the end of each phase, before committing it.
- `/ship` at the end of each day, to open a pull request from the day's branch into `main`.
- `/document-release` on Day 2, so the README matches what was built.
- `/retro` at the end of Day 2.

Git: the plan and the untouched template are the first commits on `main`, so each day's pull request has a base. Then one branch per day (`day1`, `day2`), one commit per green step or phase. Commit messages and pull request descriptions name no AI co-author: no `Co-Authored-By` trailer and no "Generated with" line.

## Two-day schedule

About seven focused hours a day. Long-running steps (the first DuckDB build, benchmark runs) are started first and the next task is done while they run.

### Day 1: a working, tested ai_if with stats and cache

| Block | Time | Work | Done when |
|---|---|---|---|
| 1 | 1 h | Phase 0. Then `/plan-eng-review` on this plan, and fold in its changes. | Both models return yes and no log probabilities; review notes applied |
| 2 | 1.5 h | Phase 1. Start the first build, and write the first failing test while it compiles. | `./build/release/duckdb` runs with `ai_if` loaded |
| 3 | 2.5 h | Phase 2, test first: settings, mock backend with markers, NULL handling, `ai_if` in WHERE, `ai_if_prob`, then the Ollama client. | `make test` green; one real query in `small` and `large` modes |
| 4 | 2 h | Phase 3, test first: `ai_if_stats()`, the cache (a rerun makes zero calls), interrupt and error handling. | Cache and stats tests green |
| End | 15 min | `/review`, commit, `/ship` the `day1` branch. | Pull request merged into `main` |

### Day 2: the adaptive cascade, the numbers, and the recording

| Block | Time | Work | Done when |
|---|---|---|---|
| 1 | 2.5 h | Phase 4, test first with mock markers: calibration rows go to both models, threshold choice, routing, the no-support case. | Cascade tests green; thresholds visible in `ai_if_stats()` |
| 2 | 2 h | Phase 5. Build the 500-row sample, start the benchmark runs, and draft the README while they run. | `bench/results.md` holds real numbers |
| 3 | 1.5 h | Phase 6: README, `demo/demo.sql`, `/document-release`, `/review`, `/ship`. Make the repo public. | A clean clone builds and passes tests from the README alone |
| 4 | 1 h | Rehearse `demo/demo.sql` once, record, `/retro`. | Recording saved |

### If Day 1 runs long

Cut in this order, and note each cut in the README's limitations:
1. The run-to-run variance check (benchmark run 6).
2. The Wilson or Clopper-Pearson stretch goal.

Never cut the mock-backend tests, the cache, the cascade, or the benchmark against true labels. Those are the project.

## Phases

Work in this order, following the schedule above. Stop at the end of each phase, show the evidence listed, and wait for review before starting the next.

### Phase 0: environment check
- `brew install cmake ninja ccache`; confirm Xcode command line tools.
- `ollama --version` is at least 0.12.11. Pull the two models.
- `curl` one request per model with `logprobs: true, top_logprobs: 10, num_predict: 1` and confirm `yes` and `no` appear among the top tokens. If a model fails this, pick another (for example `llama3.2:1b` as small, `llama3.1:8b` as large) and record why in the README.
- **Evidence:** both curl outputs, and the chosen models.

### Phase 1: scaffold
- Create the repo from `duckdb/extension-template` with submodules, then run `python3 scripts/bootstrap-template.py ai_if`.
- Remove OpenSSL. Link `duckdb_yyjson` into the loadable extension, as DuckDB's json extension does. Build with `GEN=ninja make`. The `Makefile` sets `OVERRIDE_GIT_DESCRIBE=v2.0.1`; without it DuckDB stamps a development version and the released Python package may refuse the extension.
- Link `ai_if` into the shell with `duckdb_extension_statically_link(ai_if)` in `extension_config.cmake`. DuckDB 2.0 links an extension from outside its own tree only if it is named there.
- Limit CI to macOS arm64 and Linux amd64, and turn off the reduced mode that skips macOS on pull requests.
- `scripts/check_loadable.py` loads the built extension file into the released Python package, because `make test` uses the copy linked into the test runner.
- The first build compiles all of DuckDB and is slow; later builds are incremental.
- **Evidence:** `./build/release/duckdb -c "SELECT 1"` works with the extension loaded, `SELECT version()` says `v2.0.1`, and Python `duckdb==2.0.1` loads the built extension.

### Phase 2: ai_if with the mock backend and one model
- Implement settings, the prompt, the Ollama client, probability parsing, `ai_if`, `ai_if_prob`, and the `mock` backend with its markers.
- sqllogictests in `test/sql/ai_if.test` that run on the mock backend: NULL text and NULL condition, a WHERE clause, counts, unreadable small and large answers, `ai_if` running last in both filter orders (including a filter over two columns), and a closed port giving an error that names the model and URL.
- Tests that count calls do not use `PRAGMA enable_verification`, because it reruns queries.
- **Evidence:** `make test` passes; one real query against Ollama in `small` and `large` modes.

### Phase 3: stats, cache and cancellation
- `ai_if_stats()`, `ai_if_reset_stats()`, the decision cache, the interrupt check.
- Tests cover: mock and Ollama keys differ, `SET ai_if_mode` changes the answer of a prepared statement, the cache survives a reopen, a damaged JSONL line is skipped, and clearing empties memory and file.
- **Evidence:** a rerun of the same query reports zero model calls and identical rows. Ctrl-C stops a long query within one request.

### Phase 4: the cascade
- Phases A to C above, with thresholds and calibration counts shown in `ai_if_stats()`.
- Tests with mock markers cover: the first `ai_if_calibration_rows` rows call both models and take the large answer; the thresholds chosen from a known set of `(p_small, large)` pairs; a confident row skips the large model; an uncertain row reaches it; a side with fewer than 10 supporting rows never trusts the small model; overlapping cutoffs go to the large model; fewer rows than the calibration size; the same row gets the same answer under a different filter; a rerun makes zero calls.
- **Evidence:** on the 500-row sample, `cascade` makes fewer large-model calls than `large` while agreeing with it on most rows.

### Phase 5: data and benchmark
- `scripts/make_sample.sql`: read `hf://datasets/fancyzhx/amazon_polarity/amazon_polarity/test-00000-of-00001.parquet`, take 500 rows by a fixed hash order (for example `ORDER BY hash(content) LIMIT 500`), and write `data/reviews_500.parquet`.
- `bench/run_bench.py` using the Python package `duckdb==2.0.1`, matching the submodule, loading the built extension with `allow_unsigned_extensions`. Before each run, clear the cache and unload both models (`ollama stop`). Ollama keeps recent prompts in memory, and a cascade run right after a `large` run took 18.5 s instead of 34.1 s. Runs:
  1. `large` only: the reference plan
  2. `small` only
  3. `cascade` with its defaults, and without the bound as it was first built (target 0.95, plain share, 64 calibration rows)
  4. Ordering check: `length(content) < 400 AND ai_if(...)`, comparing model calls with the row count that passes the length filter, plus a filter over two columns with `ai_if` written first
  5. Rerun with the cache on: zero calls, same rows
  6. Variance check: the `large` run three times with the cache off, counting rows whose answer changed (unit 9)
- For each run record: small calls, large calls, wall time, accuracy against `label`, and agreement with the `large` run (precision, recall, F1 on the positive class). Report agreement twice: over all rows, and over only the rows the small model decided, because calibration rows copy the large model by design.
- Write `bench/results.md` with the table and a short reading of it.
- **Evidence:** the results table.

### Phase 6: repo, README and demo
- README: one-paragraph pitch, the map of ideas above, install and build steps, the SQL surface, the cascade explained in plain words, the results table, limitations (a confidence bound that is not an exact guarantee, local models only, prompt sensitivity, run-to-run variance without the cache), and related work (flock, open_prompt, semantic_duck, LOTUS). The README does not mention or credit the course or its lessons. No AI disclosure section.
- `demo/demo.sql`: the script used in the recording (below).
- License: keep the template's MIT license.
- CI: the template's workflow, running the mock-backend tests on macOS arm64 and Linux amd64.
- **Evidence:** a clean clone builds and passes tests by following the README alone.

## Demo script for the recording, about two minutes

Run in the built shell, `./build/release/duckdb`, with `.timer on`:

1. Show 5 reviews and their labels from `data/reviews_500.parquet`.
2. `SET ai_if_mode = 'large';` then save the answers with `CREATE TABLE large_run AS ...` and count the positive ones. This takes a little over two minutes, so speed up the wait in the recording. Show `ai_if_stats()`: 500 large calls.
3. `SELECT ai_if_clear_cache(); SELECT ai_if_reset_stats(); SET ai_if_mode = 'cascade';` and save the same answers as `cascade_run`. Show `ai_if_stats()`: how many rows the small model settled, how many went to the large model, and the learned thresholds.
4. Show agreement and accuracy, comparing the two saved tables against `label`.
5. Run the cascade query again. Show zero new calls and the same answer from the cache.
6. Add `length(content) < 400` and show that only the rows passing it were sent to the model.

Talking points: what AI_IF is, why calls are the cost, how the cascade decides who answers, what the cache buys, and why the thresholds are checked with a confidence bound, which is not yet an exact guarantee.

## Done means

- The repo builds from a clean clone on macOS with the README's steps.
- `make test` passes without Ollama.
- `bench/results.md` holds real numbers from the laptop.
- `demo/demo.sql` runs top to bottom.
- The README states what was measured and what was not.
- No commit or pull request carries an AI co-author line.
