#pragma once

#include "ai_if_settings.hpp"
#include "duckdb/common/optional.hpp"

namespace duckdb {

//! Part of every cache key. Raise it when the prompt changes, so that old answers are not used for the new prompt.
static constexpr int PROMPT_VERSION = 1;

enum class ModelSize { SMALL, LARGE };

//! Something that can answer "does the condition hold for this text?"
class ModelBackend {
public:
	virtual ~ModelBackend() = default;

	//! The model's probability of yes, or nothing if its answer was neither yes nor no
	virtual optional<double> AskProbability(ModelSize size, const string &text, const string &condition) = 0;

	static unique_ptr<ModelBackend> Create(const AiIfSettings &settings);
};

} // namespace duckdb
