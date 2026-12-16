"""Load the built extension file into the released DuckDB Python package.

`make test` uses the copy of ai_if linked into the test runner, so it never
opens the .duckdb_extension file. This does. Run it after `make`:

    pip install duckdb==2.0.1
    python scripts/check_loadable.py
"""

from pathlib import Path

import duckdb

extension = Path(__file__).resolve().parent.parent / "build/release/extension/ai_if/ai_if.duckdb_extension"

connection = duckdb.connect(config={"allow_unsigned_extensions": "true"})
connection.execute(f"LOAD '{extension}'")
loaded = connection.execute("SELECT loaded FROM duckdb_extensions() WHERE extension_name = 'ai_if'").fetchone()
assert loaded == (True,), f"ai_if is not loaded: {loaded}"
print(f"ai_if loads in Python duckdb {duckdb.__version__}")
