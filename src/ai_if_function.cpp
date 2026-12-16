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
	    args.data[0], args.data[1], result, args.size(), [&](string_t text, string_t condition) {
		    return *backend->AskProbability(size, text.GetString(), condition.GetString()) >= 0.5;
	    });
}

void RegisterAiIfFunctions(ExtensionLoader &loader) {
	ScalarFunction ai_if("ai_if", {{"text", LogicalType::VARCHAR}, {"condition", LogicalType::VARCHAR}},
	                     LogicalType::BOOLEAN, AiIfFunction);
	loader.RegisterFunction(ai_if);
}

} // namespace duckdb
