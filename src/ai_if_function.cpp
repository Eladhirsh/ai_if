#include "ai_if_function.hpp"

#include "duckdb/common/vector_operations/binary_executor.hpp"
#include "duckdb/execution/expression_executor_state.hpp"
#include "duckdb/main/extension/extension_loader.hpp"
#include "model_backend.hpp"

namespace duckdb {

//! DuckDB answers NULL for a NULL argument by itself, so the models only see real text and conditions
static void AiIfFunction(DataChunk &args, ExpressionState &state, Vector &result) {
	auto settings = AiIfSettings::Read(state.GetContext());
	if (settings.mode == AiIfMode::CASCADE) {
		throw NotImplementedException(
		    "ai_if_mode 'cascade' is not written yet. Use SET ai_if_mode = 'small' or SET ai_if_mode = 'large'.");
	}
	auto size = settings.mode == AiIfMode::SMALL ? ModelSize::SMALL : ModelSize::LARGE;
	auto backend = ModelBackend::Create(settings);

	BinaryExecutor::Execute<string_t, string_t, bool>(
	    args.data[0], args.data[1], result, args.size(), [&](string_t text, string_t condition) -> optional<bool> {
		    auto p_yes = backend->AskProbability(size, text.GetString(), condition.GetString());
		    if (!p_yes) {
			    return nullopt;
		    }
		    return *p_yes >= 0.5;
	    });
}

//! The small model's probability of yes, whatever the mode
static void AiIfProbFunction(DataChunk &args, ExpressionState &state, Vector &result) {
	auto backend = ModelBackend::Create(AiIfSettings::Read(state.GetContext()));

	BinaryExecutor::Execute<string_t, string_t, double>(
	    args.data[0], args.data[1], result, args.size(), [&](string_t text, string_t condition) {
		    return backend->AskProbability(ModelSize::SMALL, text.GetString(), condition.GetString());
	    });
}

void RegisterAiIfFunctions(ExtensionLoader &loader) {
	ScalarFunction ai_if("ai_if", {{"text", LogicalType::VARCHAR}, {"condition", LogicalType::VARCHAR}},
	                     LogicalType::BOOLEAN, AiIfFunction);
	ScalarFunction ai_if_prob("ai_if_prob", {{"text", LogicalType::VARCHAR}, {"condition", LogicalType::VARCHAR}},
	                          LogicalType::DOUBLE, AiIfProbFunction);
	// A model call can time out. Without this DuckDB reports that as an internal error.
	ai_if.SetFallible();
	ai_if_prob.SetFallible();
	loader.RegisterFunction(ai_if);
	loader.RegisterFunction(ai_if_prob);
}

} // namespace duckdb
