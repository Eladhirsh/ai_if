PROJ_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))

# Configuration of extension
EXT_NAME=ai_if
EXT_CONFIG=${PROJ_DIR}extension_config.cmake

# The DuckDB version in the submodule. Without it the build is stamped as a development
# version, and released DuckDB packages refuse to load the extension. docs/UPDATING.md
# lists everything to change when the submodule moves.
export OVERRIDE_GIT_DESCRIBE ?= v2.0.1

# Include the Makefile from extension-ci-tools
include extension-ci-tools/makefiles/duckdb_extension.Makefile
