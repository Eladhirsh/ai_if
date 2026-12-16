#include "ai_if_function.hpp"

#include "duckdb/common/vector_operations/binary_executor.hpp"
#include "duckdb/execution/expression_executor_state.hpp"
#include "duckdb/main/extension/extension_loader.hpp"
#include "duckdb/planner/expression/bound_function_expression.hpp"
#include "duckdb/planner/expression/expression_barrier.hpp"
#include "duckdb/common/vector_operations/unary_executor.hpp"
#include "ollama_backend.hpp"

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

//! Shows tests how a reply from Ollama is read
static void DebugPYesFunction(DataChunk &args, ExpressionState &state, Vector &result) {
	UnaryExecutor::Execute<string_t, double>(args.data[0], result, args.size(),
	                                         [](string_t reply) { return ParseYesProbability(reply.GetString()); });
}

//! Puts the call behind DuckDB's barrier, so the filters next to it run first and remove rows before they cost a call.
//! Also keeps DuckDB from calling the model while it plans the query.
static unique_ptr<Expression> PlanModelCall(FunctionBindExpressionInput &input) {
	bool constant = true;
	for (auto &argument : input.children) {
		constant = constant && argument->IsFoldable();
	}
	if (constant) {
		// DuckDB works out constant calls while planning, and tries a failing one several times. Volatile calls wait
		// until the query runs.
		input.bound_function.SetStability(FunctionStability::VOLATILE);
	}
	return ExpressionBarrier::Wrap(
	    make_uniq<BoundFunctionExpression>(input.bound_function, std::move(input.children), nullptr));
}

static void RegisterModelFunction(ExtensionLoader &loader, const char *name, LogicalType return_type,
                                  scalar_function_t function) {
	ScalarFunction model_function(name, {{"text", LogicalType::VARCHAR}, {"condition", LogicalType::VARCHAR}},
	                              std::move(return_type), std::move(function));
	// A model call can time out. Without this DuckDB reports that as an internal error.
	model_function.SetFallible();
	// The answer depends on the settings, so DuckDB may reuse it within a query but not across queries.
	model_function.SetStability(FunctionStability::CONSISTENT_WITHIN_QUERY);
	model_function.SetBindExpressionCallback(PlanModelCall);
	loader.RegisterFunction(std::move(model_function));
}

void RegisterAiIfFunctions(ExtensionLoader &loader) {
	RegisterModelFunction(loader, "ai_if", LogicalType::BOOLEAN, AiIfFunction);
	RegisterModelFunction(loader, "ai_if_prob", LogicalType::DOUBLE, AiIfProbFunction);

	ScalarFunction debug_p_yes("ai_if_debug_p_yes", {{"reply", LogicalType::VARCHAR}}, LogicalType::DOUBLE,
	                           DebugPYesFunction);
	debug_p_yes.SetFallible();
	loader.RegisterFunction(std::move(debug_p_yes));
}

} // namespace duckdb
