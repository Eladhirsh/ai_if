#pragma once

#include "yyjson.hpp"

#include <memory>

namespace duckdb {

struct JsonDocDeleter {
	void operator()(duckdb_yyjson::yyjson_doc *doc) const {
		duckdb_yyjson::yyjson_doc_free(doc);
	}
	void operator()(duckdb_yyjson::yyjson_mut_doc *doc) const {
		duckdb_yyjson::yyjson_mut_doc_free(doc);
	}
};

//! JSON that was read, and JSON to be written. Both free themselves.
using JsonDoc = std::unique_ptr<duckdb_yyjson::yyjson_doc, JsonDocDeleter>;
using MutableJsonDoc = std::unique_ptr<duckdb_yyjson::yyjson_mut_doc, JsonDocDeleter>;

} // namespace duckdb
