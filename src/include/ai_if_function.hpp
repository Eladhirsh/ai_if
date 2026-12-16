#pragma once

#include "duckdb.hpp"

namespace duckdb {

class ExtensionLoader;

void RegisterAiIfFunctions(ExtensionLoader &loader);

} // namespace duckdb
