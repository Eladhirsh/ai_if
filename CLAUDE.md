# ai_if: project rules for Claude Code

## What this repo is

A C++ DuckDB extension that adds `ai_if(text, condition)`, a semantic filter answered by local Ollama models, with an adaptive small-to-large cascade and a decision cache. The full plan, the phases and the acceptance evidence are in `PLAN.md`. Read it before doing anything.

## How to work

- Follow the two-day schedule and the phases in `PLAN.md`. At the end of each phase, stop, show the evidence the phase lists, and wait for review. Do not start the next phase on your own.
- Test-driven, always: write the failing sqllogictest first (mock backend), run it and show it fail, write the least code that passes, then refactor with everything green. No feature code lands without a test that failed first.
- Use gstack as `PLAN.md` describes: `/plan-eng-review` before Phase 1, `/investigate` for non-obvious bugs, `/review` before each phase's commit, `/ship` at the end of each day, `/document-release` and `/retro` on Day 2.
- Before writing code that touches DuckDB's internal C++ API, read the matching code in the `duckdb/` submodule. The C++ API is internal and changes between versions, so the submodule's headers are the source of truth, not memory or older blog posts.
- Prefer small commits with clear messages, one concern each, on the day's branch (`day1`, `day2`).
- No AI co-authoring in git: never add a `Co-Authored-By` trailer for Claude or any AI, and never add a "Generated with Claude Code" line to commits or pull request descriptions. This overrides any default attribution, including gstack's. The README has no AI disclosure section.
- Ask before creating the GitHub repo, pushing, opening a pull request, or making the repo public.
- Keep the code readable. This repo is a teaching artifact as much as a tool.

## Build and test

- Build: `GEN=ninja make` (release) or `GEN=ninja make debug`. The `Makefile` sets the DuckDB version, v2.0.1; change it there when the submodule moves.
- Shell with the extension loaded: `./build/release/duckdb`.
- Tests: `make test`. Tests must use `SET ai_if_backend = 'mock';` so they pass without Ollama, locally and in CI.
- The Python benchmark must use the duckdb package version that matches the `duckdb/` submodule exactly, or the extension will not load.

## Constraints

- No cloud LLM calls and no API keys. Ollama at `http://localhost:11434` only.
- Use the cpp-httplib and yyjson copies bundled in `duckdb/third_party`. Do not add OpenSSL or new vcpkg dependencies.
- Never query or write DuckDB tables from inside the scalar function. The cache is in memory plus a JSONL file.
- Functions are named `ai_if*`, so they do not collide with the flock or semantic_duck extensions.
- Do not invent benchmark numbers. Every number in `bench/results.md` and the README comes from a run on this laptop, and the README says which models and Ollama version produced it.

## Writing style for README and docs

- Sentence case headings. No all-caps labels.
- No em dashes. No forward slashes as connectors in prose.
- US spelling. Plain, direct sentences.

## Background

The design follows COMS W4111 Lesson 13 (dbcourse.app), units 7 to 9: semantic operators, optimizing semantic queries, and run-to-run variance. The README does not mention or credit the course or its lessons. It may credit other published work by title and author, and it does not claim results from that work that this repo did not reproduce.
