"""Compare the cascade with using one model for every row, on 500 reviews and the local Ollama server.

    pip install duckdb==2.0.1
    mkdir -p data && ./build/release/duckdb < scripts/make_sample.sql
    python bench/run_bench.py

`--condition 'The review is negative'` asks about another condition. The labels say only whether a review is positive,
so for any other condition there is no score by label.

Prints tables in Markdown, and writes every run to bench/results.json. Each run starts with an empty cache and with both
models unloaded and loaded again, because Ollama answers faster when it has just seen the same prompt. Loading is not
part of the measured time. A full benchmark takes about 15 minutes on an M4 Pro.

Keep the laptop plugged in and awake, with the lid open. The script stops if it starts on battery, unless you pass
--allow-battery. It leaves out the time of any run during which the machine slept, and of any run that started or ended
on battery, unless you passed --allow-battery. The power source at both ends of every run is saved with the results.
"""

import argparse
import hashlib
import json
import platform
import re
import statistics
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path

import duckdb

ROOT = Path(__file__).resolve().parent.parent
EXTENSION = ROOT / "build/release/extension/ai_if/ai_if.duckdb_extension"
SAMPLE = ROOT / "data/reviews_500.parquet"
CONDITION = "The review is positive"  # The default; --condition asks about another
SMALL, LARGE = "qwen2.5:0.5b", "qwen2.5:7b"
OLLAMA = "http://localhost:11434"
BATTERY = "Battery Power"  # As pmset says it
PROMPT_VERSION = 1  # As in src/include/model_backend.hpp

# The cascade with its defaults, and as it was before the confidence bound: a side was trusted when the plain share of
# agreement met the target
DEFAULT_PLAN = "cascade, bound (default)"
PLANS = {
    "large": ("large", {}),
    "small": ("small", {}),
    DEFAULT_PLAN: ("cascade", {"ai_if_target": 0.90, "ai_if_confidence": 0.95, "ai_if_calibration_rows": 100}),
    "cascade, no bound": ("cascade", {"ai_if_target": 0.95, "ai_if_confidence": 0.5, "ai_if_calibration_rows": 64}),
}


def agreement(answers, reference):
    """How well the answers match the reference. None is a missing answer, which never matches."""
    pairs = list(zip(answers, reference))
    both_yes = sum(a is True and r is True for a, r in pairs)
    said_yes = sum(a is True for a, _ in pairs)
    are_yes = sum(r is True for _, r in pairs)
    precision = both_yes / said_yes if said_yes else None
    recall = both_yes / are_yes if are_yes else None
    f1 = 2 * precision * recall / (precision + recall) if precision and recall else None
    same = sum(a is not None and a == r for a, r in pairs)
    return {"rows": len(pairs), "same": same, "precision": precision, "recall": recall, "f1": f1}


def slept(wall_seconds, awake_seconds):
    """macOS stops the awake clock while it sleeps, but not the wall clock. A gap of more than 2 seconds is a sleep."""
    return wall_seconds - awake_seconds > 2


def power_source(pmset_output):
    """Where the power comes from, as `pmset -g batt` says, or None when it does not say."""
    match = re.search(r"Now drawing from '([^']+)'", pmset_output)
    return match.group(1) if match else None


def read_power_source():
    """The power source now, or None where `pmset` does not exist, as on Linux"""
    try:
        return power_source(subprocess.run(["pmset", "-g", "batt"], capture_output=True, text=True).stdout)
    except FileNotFoundError:
        return None


def on_battery(run):
    """Whether the laptop ran on battery when the run started or when it ended."""
    return BATTERY in (run.get("power_at_start"), run.get("power"))


def timing(rounds, allow_battery=False):
    """Median and range of the seconds, without the rounds during which the machine slept, and without the rounds on
    battery unless the benchmark was told to allow them."""
    slept_rounds = sum(run["slept"] for run in rounds)
    battery_rounds = sum(not run["slept"] and on_battery(run) for run in rounds) if not allow_battery else 0
    kept = [run["seconds"] for run in rounds if not run["slept"] and (allow_battery or not on_battery(run))]
    text = f"{statistics.median(kept):.1f} ({min(kept):.1f} to {max(kept):.1f})" if kept else "-"
    reasons = [reason for count, reason in ((slept_rounds, "slept"), (battery_rounds, "on battery")) if count]
    left_out = slept_rounds + battery_rounds
    if len(reasons) == 1:
        text += f", {left_out} round{'s' if left_out > 1 else ''} left out: {reasons[0]}"
    elif reasons:
        text += f", {left_out} rounds left out: {slept_rounds} slept, {battery_rounds} on battery"
    return text


def sql_string(text):
    """Text as a SQL string literal: in quotes, with any quote in it doubled."""
    return "'" + text.replace("'", "''") + "'"


def model_key(backend, model, text, condition=CONDITION):
    """The key of one model's answer in the cache file, as DecisionCache::Key makes it."""
    digest = hashlib.sha256()
    for part in (backend, model, str(PROMPT_VERSION), condition, text):
        part = part.encode()
        digest.update(f"{len(part)}:".encode() + part)
    return digest.hexdigest()


def connect(rows, mode, cache, backend, settings):
    """A new database with the rows in a table, both models loaded, and nothing counted yet."""
    connection = duckdb.connect(config={"allow_unsigned_extensions": "true"})
    connection.execute(f"LOAD '{EXTENSION}'")
    defaults = {
        "ai_if_backend": backend,
        "ai_if_url": OLLAMA,
        "ai_if_small_model": SMALL,
        "ai_if_large_model": LARGE,
        "ai_if_cache_path": str(cache),
    }
    for name, value in {**defaults, **settings}.items():
        connection.execute(f"SET {name} = {value!r}")
    connection.execute("CREATE TABLE reviews(id INTEGER, label INTEGER, title VARCHAR, content VARCHAR)")
    connection.executemany("INSERT INTO reviews VALUES (?, ?, ?, ?)", [(i, *row) for i, row in enumerate(rows)])
    # One call to each model, without the cache, so that loading them is not measured
    connection.execute("SET ai_if_cache = false")
    connection.execute("SET ai_if_mode = 'large'")
    connection.execute("SELECT ai_if('Hello', 'It is a greeting'), ai_if_prob('Hello', 'It is a greeting')").fetchall()
    connection.execute("SET ai_if_cache = true")
    connection.execute(f"SET ai_if_mode = '{mode}'")
    connection.execute("SELECT ai_if_reset_stats()").fetchall()
    return connection


def stats(connection, condition):
    cursor = connection.execute("SELECT * FROM ai_if_stats() WHERE condition = ?", [condition])
    return dict(zip([column[0] for column in cursor.description], cursor.fetchone()))


def run_once(rows, mode, folder, backend="ollama", settings=None, condition=CONDITION):
    """Answer every row once, then once more from the cache."""
    cache = folder / "cache.jsonl"
    cache.unlink(missing_ok=True)
    connection = connect(rows, mode, cache, backend, settings or {})
    query = f"SELECT id, ai_if(content, {sql_string(condition)}) AS answer FROM reviews"

    power_at_start = read_power_source()
    start, wall_start = time.perf_counter(), time.time()
    connection.execute(f"CREATE TABLE first AS {query}")
    seconds, wall_seconds = time.perf_counter() - start, time.time() - wall_start
    counts = stats(connection, condition)

    connection.execute("SELECT ai_if_reset_stats()").fetchall()
    connection.execute(f"CREATE TABLE second AS {query}")
    again = stats(connection, condition)
    changed = connection.execute("SELECT count(*) FROM (FROM first EXCEPT FROM second)").fetchone()[0]
    answers = [answer for _, answer in connection.execute("FROM first ORDER BY id").fetchall()]
    connection.close()

    # The small model decided a row alone if the large one left no answer for it in the cache file
    known = {json.loads(line)["key"] for line in cache.read_text().splitlines()}
    small_decided = [mode == "cascade" and model_key(backend, LARGE, row[2], condition) not in known for row in rows]
    if sum(small_decided) != counts["small_decided"]:
        raise RuntimeError("the cache keys do not match the extension's")

    return {
        "seconds": seconds,
        "slept": slept(wall_seconds, seconds),
        "power_at_start": power_at_start,
        "power": read_power_source(),
        "model_seconds": counts["model_seconds"],
        "calibration_rows": counts["calibration_rows"],
        "small_calls": counts["small_calls"],
        "large_calls": counts["large_calls"],
        "unreadable": counts["unreadable"],
        "lo": counts["lo"],
        "hi": counts["hi"],
        "rerun_calls": again["small_calls"] + again["large_calls"],
        "rerun_changed": changed,
        "answers": answers,
        "small_decided": small_decided,
    }


def filter_order(rows, folder, backend="ollama", condition=CONDITION):
    """Count the calls when a cheap filter stands next to ai_if. The small model is enough for that."""
    call = f"ai_if(content, {sql_string(condition)})"
    checks = []
    for cheap, where in (
        ("length(content) < 400", "{cheap} AND {call}"),
        ("length(content) > 20 * length(title)", "{call} AND {cheap}"),
    ):
        cache = folder / "filter_order.jsonl"
        cache.unlink(missing_ok=True)
        connection = connect(rows, "small", cache, backend, {})
        passing = connection.execute(f"SELECT count(*) FROM reviews WHERE {cheap}").fetchone()[0]
        connection.execute(f"SELECT count(*) FROM reviews WHERE {where.format(cheap=cheap, call=call)}").fetchall()
        checks.append(
            {
                "filter": where.format(cheap=cheap, call="ai_if(...)"),
                "rows_passing": passing,
                "calls": stats(connection, condition)["small_calls"],
            }
        )
        connection.close()
    return checks


def unload_models():
    for model in (SMALL, LARGE):
        subprocess.run(["ollama", "stop", model], check=True, capture_output=True)
    time.sleep(2)


def environment():
    def ollama(path):
        with urllib.request.urlopen(OLLAMA + path) as reply:
            return json.load(reply)

    digests = {model["name"]: model["digest"][:12] for model in ollama("/api/tags")["models"]}
    chip = platform.processor()
    if platform.system() == "Darwin":
        chip = subprocess.check_output(["sysctl", "-n", "machdep.cpu.brand_string"], text=True).strip()
    return {
        "power": read_power_source(),
        "date": time.strftime("%Y-%m-%d"),
        "chip": chip,
        "system": platform.platform(),
        "duckdb": duckdb.__version__,
        "ollama": ollama("/api/version")["version"],
        "models": {model: digests.get(model) for model in (SMALL, LARGE)},
    }


def percent(part, whole):
    return f"{part} of {whole} ({100 * part / whole:.1f}%)" if whole else "-"


def number(value):
    return "-" if value is None else f"{value:.3f}"


def summarize(runs, labels, allow_battery=False):
    """Markdown tables. Scores come from the first round, times from all rounds. The labels say whether each review is
    positive, so they score only that condition: for any other, labels is None and there is no score by label."""
    reference = runs["large"][0]["answers"]
    lines = [
        "| Plan | Small calls | Large calls | Seconds, median (range) | Correct by label |",
        "|---|---|---|---|---|",
    ]
    for plan, rounds in runs.items():
        first = rounds[0]
        correct = agreement(first["answers"], labels) if labels else None
        lines.append(
            f"| {plan} | {first['small_calls']} | {first['large_calls']} "
            f"| {timing(rounds, allow_battery)} "
            f"| {percent(correct['same'], correct['rows']) if correct else '-'} |"
        )
    lines += [
        "",
        "| Agreement with `large` | Rows | Same answer | Precision | Recall | F1 |",
        "|---|---|---|---|---|---|",
    ]
    for plan, rounds in runs.items():
        if plan == "large":
            continue
        alone = rounds[0]["small_decided"]
        groups = {"all rows": [True] * len(alone)}
        if any(alone):
            groups["small model alone"] = alone
        for group, chosen in groups.items():
            score = agreement(
                [a for a, c in zip(rounds[0]["answers"], chosen) if c], [r for r, c in zip(reference, chosen) if c]
            )
            lines.append(
                f"| {plan}, {group} | {score['rows']} | {percent(score['same'], score['rows'])} "
                f"| {number(score['precision'])} | {number(score['recall'])} | {number(score['f1'])} |"
            )
    lines += [
        "",
        "| Plan | Cutoffs lo and hi, each round | Answers that changed from round 1 | Calls in a rerun | Changed in a rerun |",
        "|---|---|---|---|---|",
    ]
    for plan, rounds in runs.items():
        cutoffs = ", ".join(f"{number(run['lo'])} and {number(run['hi'])}" for run in rounds)
        changed = [sum(a != b for a, b in zip(run["answers"], rounds[0]["answers"])) for run in rounds[1:]]
        lines.append(
            f"| {plan} | {cutoffs if 'cascade' in plan else '-'} | {', '.join(map(str, changed)) or '-'} "
            f"| {max(run['rerun_calls'] for run in rounds)} | {max(run['rerun_changed'] for run in rounds)} |"
        )
    return "\n".join(lines)


def parse_arguments(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--condition", default=CONDITION, help=f"what to ask about each review (default: {CONDITION})")
    parser.add_argument("--rounds", type=int, default=3, help="how often to run every plan")
    parser.add_argument("--backend", default="ollama", choices=["ollama", "mock"], help="mock tries the script out")
    parser.add_argument(
        "--allow-battery", action="store_true", help="run, and keep the times, when the laptop is not plugged in"
    )
    parser.add_argument("--output", type=Path, default=ROOT / "bench/results.json")
    return parser.parse_args(arguments)


def main():
    arguments = parse_arguments()
    if arguments.backend == "ollama":
        setup = environment()
        if setup["power"] == BATTERY and not arguments.allow_battery:
            sys.exit("The laptop runs on battery. Plug it in so that the times compare, or pass --allow-battery.")
        print(f"{setup}\n", flush=True)
    else:
        setup = {"backend": "mock"}

    rows = duckdb.sql(f"SELECT label, title, content FROM '{SAMPLE}'").fetchall()
    positive = [label == 1 for label, _, _ in rows]
    labels = positive if arguments.condition == CONDITION else None
    runs = {plan: [] for plan in PLANS}
    with tempfile.TemporaryDirectory() as folder:
        for round_number in range(1, arguments.rounds + 1):
            for plan, (mode, settings) in PLANS.items():
                if arguments.backend == "ollama":
                    unload_models()
                run = run_once(rows, mode, Path(folder), arguments.backend, settings, arguments.condition)
                runs[plan].append(run)
                print(
                    f"round {round_number}, {plan}: {run['seconds']:.1f} s, {run['large_calls']} large calls",
                    flush=True,
                )
        order = filter_order(rows, Path(folder), arguments.backend, arguments.condition)

    print(f"\nCondition: {arguments.condition}\n\n" + summarize(runs, labels, arguments.allow_battery) + "\n")
    print("| Filter | Rows that pass the cheap part | Model calls |\n|---|---|---|")
    for check in order:
        print(f"| `{check['filter']}` | {check['rows_passing']} | {check['calls']} |")

    result = {
        "environment": setup,
        "condition": arguments.condition,
        "labels": positive,
        "runs": runs,
        "filter_order": order,
    }
    arguments.output.write_text(json.dumps(result) + "\n")


if __name__ == "__main__":
    main()
