# ai_if

A DuckDB extension that adds `ai_if(text, condition)`, a semantic filter answered by local Ollama models.

This is work in progress for COMS W4111. `ai_if` works with one model at a time. The cascade, the decision cache and the stats are not written yet, so choose a mode first. The design is in [PLAN.md](PLAN.md).

```sql
SET ai_if_mode = 'large';  -- or 'small'
SELECT ai_if('I loved every page.', 'The review is positive');
```

This needs [Ollama](https://ollama.com) 0.12.11 or later, with `qwen2.5:0.5b` and `qwen2.5:7b` pulled.

## Build and test

```sh
git clone --recurse-submodules <this repository>
brew install cmake ninja ccache python
GEN=ninja make
make test
```

The tests need Python 3.10 or later, which is newer than the one Apple ships. They do not need Ollama.
