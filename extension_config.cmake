# This file is included by DuckDB's build system. It specifies which extension to load

# Extension from this repo
duckdb_extension_load(ai_if
    SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}
)

# Build ai_if into the duckdb shell, so ./build/release/duckdb has it without a LOAD.
# DuckDB 2.0 links an extension from outside its own tree only if it is named here.
duckdb_extension_statically_link(ai_if)
