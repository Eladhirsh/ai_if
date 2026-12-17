cmake_minimum_required(VERSION 3.5)

set(TARGET_NAME ai_if)
set(EXTENSION_NAME ${TARGET_NAME}_extension)
set(LOADABLE_EXTENSION_NAME ${TARGET_NAME}_loadable_extension)

project(${TARGET_NAME})

set(CMAKE_CXX_STANDARD
    "17"
    CACHE STRING "C++ standard to enforce")
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# HTTP, JSON and SHA-256 come from the copies DuckDB bundles, so there is
# nothing to install. Plain HTTP to localhost needs no OpenSSL.
include_directories(
  src/include duckdb/third_party/httplib duckdb/third_party/mbedtls/include
  duckdb/third_party/yyjson/include)

set(EXTENSION_SOURCES
    src/ai_if_extension.cpp
    src/ai_if_function.cpp
    src/ai_if_settings.cpp
    src/cascade.cpp
    src/decision_cache.cpp
    src/model_backend.cpp
    src/ollama_backend.cpp
    src/session_state.cpp)

build_static_extension(${TARGET_NAME} ${EXTENSION_SOURCES})
build_loadable_extension(${TARGET_NAME} " " ${EXTENSION_SOURCES})

# The default build already gets these from the DuckDB library it links. Builds
# with EXTENSION_STATIC_BUILD=0 do not, so name them here, as DuckDB's json and
# parquet extensions do.
target_link_libraries(${LOADABLE_EXTENSION_NAME} duckdb_mbedtls duckdb_yyjson)

install(
  TARGETS ${EXTENSION_NAME}
  EXPORT "${DUCKDB_EXPORT_SET}"
  LIBRARY DESTINATION "${INSTALL_LIB_DIR}"
  ARCHIVE DESTINATION "${INSTALL_LIB_DIR}")
