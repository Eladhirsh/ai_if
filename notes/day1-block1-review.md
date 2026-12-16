# Day 1, block 1: Phase 0 evidence and plan review

Date: 2026-12-16. Review target: `PLAN.md`. All 14 changes were approved and applied to `PLAN.md` on 2026-12-16.

## Phase 0 evidence

Machine: Apple M4 Pro, 24 GB. Apple clang 21.0.0, cmake 4.5.1, ninja 1.13.2, ccache 4.14.3, Ollama 0.40.16.
Models: small `qwen2.5:0.5b` (a8b0c5157701), large `qwen2.5:7b` (845dbda0ea48). Both as planned.

Request: the prompt from `PLAN.md`, `think: false`, `temperature: 0`, `num_predict: 1`, `logprobs: true`, `top_logprobs: 10`.
Text: "I love this blender. It works perfectly and I use it every day." Both returned HTTP 200 and `yes`.

| Model | Top tokens (log probability) |
|---|---|
| qwen2.5:0.5b | yes -0.3409, Yes -1.2733, no -4.8166, No -7.8735, positive -8.4831, " Yes" -9.3839, " yes" -10.4739, YES -10.8600, 肯定 -11.2357, good -11.2376 |
| qwen2.5:7b | yes -0.1012, Yes -2.3412, " yes" -10.4143, _yes -14.5512, " Yes" -15.4356, YES -15.8677, " oui" -18.8208, .Yes -20.0377, "Yes -20.4405, " YES" -20.9147 |

The 7B model had no form of "no" in its top 10 for this text. A missing side counts as zero.

Eight hand-written reviews, probability of yes:

| Expected | Small | Large | Text |
|---|---|---|---|
| positive | 0.9915 | 1.0000 | I love this blender... |
| negative | 0.1898 | 0.0000 | Terrible. It broke after two days... |
| positive | 0.9874 | 1.0000 | Best novel I have read this year... |
| negative | 0.0543 | 0.0000 | Boring plot, flat characters... |
| positive | 0.9708 | 0.9948 | I was skeptical, but... great value |
| negative | 0.1279 | 0.0000 | ...the battery dies in an hour |
| mixed | 0.1622 | 0.0000 | The sound is great but the strap broke... |
| negative | 0.9031 | 0.0000 | Great, another charger that stops working in a week |

### Requests in flight (temporary Ollama server, OLLAMA_NUM_PARALLEL=8, 48 synthetic reviews, about 496 characters each)

| Model | In flight | Seconds | ms per row |
|---|---|---|---|
| 7B | 1 | 13.49 | 281 |
| 7B | 2 | 13.49 | 281 |
| 7B | 4 | 13.09 | 273 |
| 7B | 8 | 13.58 | 283 |
| 0.5B | 1 | 1.31 | 27 |
| 0.5B | 8 | 1.14 | 24 |

An earlier run with 64 shorter texts gave the 7B model 13.93 s at 1 and 12.29 s at 8.

### DuckDB 2.0.1 probes (500 synthetic rows, 200 pass the cheap filter, a counting Python function stands in for `ai_if`)

| Query shape | Calls |
|---|---|
| `length(content) < 400` with the model call, either order | 200 |
| filter over two columns, cheap filter written first | 200 |
| filter over two columns, model call written first | 500 |
| same, model call wrapped in `__internal_barrier` | 200 |
| same call twice in SELECT: consistent function, volatile function | 500, 1000 |
| EXPLAIN of a call on constants: consistent, volatile | 1, 0 |

## Findings and recommended changes

Format: severity, confidence, place in `PLAN.md`. DuckDB paths are in the `v2.0.1` source.

### Wrong answers or broken guarantees

1. **[CRITICAL] (10/10) line 92, the cache key omits the backend.** Mock answers and real answers would share keys, so a mock test run could feed fake decisions into a benchmark. Change: add the backend to the key, length-prefix each part, and give every test its own temporary cache path.
2. **[CRITICAL] (9/10) line 96, a cascade rerun is not guaranteed to match.** Cutoffs are relearned in each query, from whichever rows arrive first. A different filter or thread order can change the cutoffs, and so the answers and calls. Change: also cache the final cascade answer, keyed by both models, target, calibration size, backend, prompt version, condition and text.
3. **[CRITICAL] (10/10) lines 81 to 86, the two cutoffs can overlap.** With 20 clear yes rows, 20 clear no rows and one no at 0.5, the rules give hi = 0.5 and lo = 0.9, so a row at 0.5 is both yes and no. Change: if `hi <= lo`, send rows in the overlap to the large model.
4. **[CRITICAL] (9/10) line 72, the fallback cannot work.** With one generated token, the text is the top token, which was already checked. Change: an unreadable small answer goes to the large model; an unreadable large answer returns NULL. Count both.
5. **[CRITICAL] (9/10) line 100, errors need a declaration.** DuckDB reports an exception from a function not marked fallible as an internal error (`scalar_function.hpp`, `SetFallible`). Change: mark `ai_if` and `ai_if_prob` fallible, and stable only within one query (`CONSISTENT_WITHIN_QUERY`) because `SET` changes the answer.

### Claims that need correcting

6. **[CRITICAL] (10/10) line 25, DuckDB does not always run the cheap filter first.** It does for the demo query, because the length filter moves into the scan. With a filter over two columns and the model call written first, all 500 rows were sent. Change: have `ai_if` wrap itself in DuckDB's `ExpressionBarrier` so it runs last, test both orders, and add the two-column case to benchmark run 4. If the wrapper does not work from an extension, document the limit.
7. **[INFORMATIONAL] (9/10) lines 62, 100 and 176, parallel requests do not help here.** See the timing table. Change: send requests one at a time, drop the thread pool and `ai_if_max_in_flight`, and report the measurement in the README.
8. **[INFORMATIONAL] (9/10) line 88, the stretch goal cannot work with 64 calibration rows.** At target 0.95, one side needs 59 rows in perfect agreement (Clopper-Pearson, one-sided 95%) or 52 (Wilson). A balanced sample of 64 has about 32 per side, so the small model would never be trusted. Change: if the stretch goal is built, use at least 150 calibration rows.
9. **[INFORMATIONAL] (9/10) line 192, agreement is inflated by calibration rows.** They copy the large model by design. Change: also report agreement on only the rows the small model decided.

### Setup and usability

10. **[CRITICAL] (8/10) lines 165 and 185, the build must be told it is v2.0.1.** DuckDB's `CMakeLists.txt` stamps a development version unless `DUCKDB_VERSION` or `OVERRIDE_GIT_DESCRIBE` is set, whatever the submodule's tag. The released Python package may then refuse the extension (not tested, nothing is built yet). Change: build with `DUCKDB_VERSION=v2.0.1`, check `SELECT version()` and a Python load in Phase 1, pin Python `duckdb==2.0.1`, and link `duckdb_yyjson` into the loadable extension as DuckDB's json extension does.
11. **[CRITICAL] (8/10) line 100, Ctrl-C would appear to hang.** All 500 rows arrive as one chunk, about 140 s of large model calls. Change: check for an interrupt before each request and set a request timeout.
12. **[INFORMATIONAL] (8/10) line 203, the demo does not fit in two minutes.** The large run alone is about 140 s at 281 ms per row (estimated from synthetic text). Step 4 also compares runs that were never saved. Change: save each run to a table and speed up the wait in the recording.
13. **[INFORMATIONAL] (8/10) line 200, limit CI.** The template also builds Windows and WebAssembly, where local HTTP is extra work. Change: build macOS arm64 and Linux amd64 only.
14. **[INFORMATIONAL] (10/10) line 120, `main` needs a first commit.** Otherwise the `day1` pull request has nothing to merge into. Change: commit the plan and untouched template to `main`, then branch.

## Proposed file layout

```
src/ai_if_extension.cpp   registers functions and settings
src/ai_if_function.cpp    per-chunk flow: NULLs, cache, routing
src/model_backend.cpp     Ollama client, mock, probability parsing
src/cascade.cpp           threshold selection and routing, no I/O
src/decision_cache.cpp    memory map and JSONL file
src/session_state.cpp     counters and per-query calibration
```

```
row -> NULL? -> NULL
    -> final answer cached? -> answer
    -> calibrating? -> ask both, answer with large, store the pair
    -> ask small -> p >= hi -> yes
                 -> p <= lo -> no
                 -> between, overlap or unreadable -> ask large -> answer, or NULL if unreadable
```

The state mutex is never held during a model call.

## Tests to add to the plan

- Phase 2: NULL text and NULL condition; closed port gives an error naming the model and URL; unreadable small and large answers; model call runs last in both filter orders.
- Phase 3: mock and Ollama keys differ; `SET ai_if_mode` changes the answer of a prepared statement; cache survives a reopen; a damaged JSONL line is skipped; clear empties memory and file.
- Phase 4: overlap goes to the large model; fewer rows than the calibration size; same row gives the same cascade answer under a different filter; a rerun makes zero calls.
- Do not use `PRAGMA enable_verification` in tests that count calls, since it reruns queries.

## Not in scope

Batching several rows into one prompt, cloud models, community extension publishing, Windows and WebAssembly builds.

## GSTACK REVIEW REPORT

| Review | Trigger | Why | Runs | Status | Findings |
|--------|---------|-----|------|--------|----------|
| Eng Review | `/plan-eng-review` | Architecture & tests (required) | 1 | CLEAR | 14 issues, all approved and applied to the plan |
| Outside Review | codex | Independent 2nd opinion | 0 | disabled | disabled in gstack settings |

- **VERDICT:** ENG CLEARED, ready to implement.

NO UNRESOLVED DECISIONS
