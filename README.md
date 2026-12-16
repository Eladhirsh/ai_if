# ai_if

A DuckDB extension that adds `ai_if(text, condition)`, a semantic filter answered by local Ollama models.

This is work in progress for COMS W4111. The benchmark and the full README come next. The design is in [PLAN.md](PLAN.md).

```sql
SELECT ai_if('I loved every page.', 'The review is positive');
```

This needs [Ollama](https://ollama.com) 0.12.11 or later, with `qwen2.5:0.5b` and `qwen2.5:7b` pulled.

`SELECT * FROM ai_if_stats();` shows how many rows each condition needed, and how many calls each model got in this session.

## The cascade

A large model answers better, and a small one answers faster. `ai_if` uses both:

1. Both models answer the first 64 rows of a query that have no remembered answer yet, and the large model's answer counts.
2. From those pairs, `ai_if` learns two cutoffs for the small model's probability of yes. At `hi` or above the small model's yes can be trusted, and at `lo` or below its no can. Trusted means that it agreed with the large model on at least 95% of the rows on that side, with at least 10 rows there.
3. After that the small model answers every row it can be trusted with. The large model answers the rest.

The cutoffs come from a small sample, so they are an estimate and not a guarantee. On the remaining rows the two models can agree less often than the target. A query with only a few new rows never gets past step 1, and then costs a little more than the large model alone.

- `SET ai_if_target = 0.9;` trusts the small model sooner.
- `SET ai_if_calibration_rows = 100;` learns from more rows.
- `SET ai_if_mode = 'large';` or `'small'` uses one model for everything.

## The decision cache

Every answer is kept in `.ai_if_cache.jsonl` in the current directory, so running a query again makes no model calls and returns the same rows. The file holds hashes and probabilities, not your text.

- `SET ai_if_cache_path = 'other.jsonl';` uses another file.
- `SET ai_if_cache = false;` asks the models every time.
- `SELECT ai_if_clear_cache();` empties the cache. Do this after pulling a new version of a model under the same name, because the cache knows models only by name. Other DuckDB programs that are already running keep the answers they have loaded, so restart them too.

Ctrl-C stops a query after the model call that is running. The answers it already has stay in the cache.

## Build and test

```sh
git clone --recurse-submodules <this repository>
brew install cmake ninja ccache python
GEN=ninja make
make test
```

The tests need Python 3.10 or later, which is newer than the one Apple ships. They do not need Ollama.
