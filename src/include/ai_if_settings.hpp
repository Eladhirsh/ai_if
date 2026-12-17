#pragma once

#include "duckdb.hpp"

namespace duckdb {

class ExtensionLoader;

enum class AiIfBackend { OLLAMA, MOCK };
enum class AiIfMode { SMALL, LARGE, CASCADE };

//! The ai_if_* settings, read again for every chunk of rows
struct AiIfSettings {
	AiIfBackend backend;
	string url;
	AiIfMode mode;
	string small_model;
	string large_model;
	double target;
	double confidence;
	idx_t calibration_rows;
	bool use_cache;
	string cache_path;

	static void Register(ExtensionLoader &loader);
	static AiIfSettings Read(ClientContext &context);
};

} // namespace duckdb
