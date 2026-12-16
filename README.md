# ai_if

A DuckDB extension that adds `ai_if(text, condition)`, a semantic filter answered by local Ollama models.

This is work in progress for COMS W4111. The extension builds and loads, but `ai_if` itself is not written yet. The design is in [PLAN.md](PLAN.md).

## Build and test

```sh
git clone --recurse-submodules <this repository>
brew install cmake ninja ccache python
GEN=ninja make
make test
```

The tests need Python 3.10 or later, which is newer than the one Apple ships.
