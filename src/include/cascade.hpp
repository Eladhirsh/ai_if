#pragma once

#include "duckdb.hpp"

namespace duckdb {

//! The small model is trusted on one side only if at least this many calibration rows lie there
static constexpr idx_t MIN_SUPPORT = 10;

} // namespace duckdb
