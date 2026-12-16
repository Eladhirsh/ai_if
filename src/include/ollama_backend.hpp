#pragma once

#include "model_backend.hpp"

namespace duckdb {

unique_ptr<ModelBackend> CreateOllamaBackend(const AiIfSettings &settings);

//! Reads the probability of yes from the JSON reply of Ollama's /api/chat. Returns nothing if the first token was
//! neither yes nor no.
optional<double> ParseYesProbability(const string &reply);

} // namespace duckdb
