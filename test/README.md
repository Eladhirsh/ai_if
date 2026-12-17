# Testing this extension
This directory contains all the tests for this extension. The `sql` directory holds tests that are written as [SQLLogicTests](https://duckdb.org/dev/sqllogictest/intro.html). DuckDB aims to have most its tests in this format as SQL statements, so for the ai_if extension, this should probably be the goal too.

The root makefile contains targets to build and run all of these tests. To run the SQLLogicTests:
```bash
make test
```
or 
```bash
make test_debug
```

The tests set `ai_if_backend = 'mock'`, so they run without Ollama. The mock reads markers in the text, such as
`[small=0.83]` or `[large=yes]`, to decide what each model says. The markers are listed at the top of
`src/model_backend.cpp`.