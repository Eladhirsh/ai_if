#include "ai_if_function.hpp"

#include "decision_cache.hpp"
#include "duckdb/common/vector/string_vector.hpp"
#include "duckdb/common/vector_operations/binary_executor.hpp"
#include "duckdb/common/vector_operations/ternary_executor.hpp"
#include "duckdb/common/vector_operations/unary_executor.hpp"
#include "duckdb/execution/expression_executor_state.hpp"
#include "duckdb/main/extension/extension_loader.hpp"
#include "duckdb/planner/expression/bound_function_expression.hpp"
#include "duckdb/planner/expression/expression_barrier.hpp"
#include "ollama_backend.hpp"
#include "session_state.hpp"

#include <chrono>

namespace duckdb {

//! The answer that a probability of yes stands for, or nothing if there is none
static optional<bool> IsYes(optional<double> p_yes) {
	if (!p_yes) {
		return nullopt;
	}
	return *p_yes >= 0.5;
}

//! Answers questions about one chunk of rows, from the cache if it can, and counts what that takes
class CachedModels {
public:
	CachedModels(ClientContext &context_p, const AiIfSettings &settings_p)
	    : context(context_p), settings(settings_p), session(SessionState::Get(context)),
	      backend(ModelBackend::Create(settings)) {
		if (settings.use_cache) {
			cache = DecisionCache::Get(context, settings.cache_path);
		}
	}

	//! Answers one row and counts it. The function gets the answer, and can ask more than one model for it.
	template <class FUNC>
	auto AnswerRow(const string &condition, FUNC &&answer) -> decltype(answer()) {
		session->Count(condition, [](ConditionStats &counts) { counts.rows++; });
		auto calls_before = calls;
		auto result = answer();
		if (calls == calls_before) {
			session->Count(condition, [](ConditionStats &counts) { counts.cache_hits++; });
		}
		return result;
	}

	//! The model's probability of yes, or nothing if its answer was neither yes nor no
	optional<double> AskProbability(ModelSize size, const string &text, const string &condition) {
		if (!cache) {
			return AskModel(size, text, condition).p_yes;
		}
		auto key = ModelKey(size, text, condition);
		auto known = cache->Find(key);
		if (known) {
			return known->p_yes;
		}
		return cache->Remember(context, key, AskModel(size, text, condition)).p_yes;
	}

	//! Yes, no, or nothing if the large model was asked and could not judge the text. The answer is remembered, because
	//! every query learns its own cutoffs, and the same row could get another answer in the next one.
	optional<bool> AskCascade(const string &text, const string &condition) {
		if (!cache) {
			return RunCascade(text, condition);
		}
		auto key = CascadeKey(text, condition);
		auto known = cache->Find(key);
		if (!known) {
			Decision decision;
			auto answer = RunCascade(text, condition);
			if (answer) {
				decision.p_yes = *answer ? 1 : 0;
			}
			known = cache->Remember(context, key, decision);
		}
		return IsYes(known->p_yes);
	}

private:
	//! Lets the small model decide where this query has learned to trust it, and the large one everywhere else
	optional<bool> RunCascade(const string &text, const string &condition) {
		// Another connection can change a global setting while this query runs. What was learned under the old settings
		// must not decide under the new ones, so the key covers the settings too.
		auto calibration = session->GetCalibration(CascadeKey("", condition));
		auto cutoffs = calibration->Learned();
		if (!cutoffs) {
			return Calibrate(*calibration, text, condition);
		}
		if (cutoffs->TrustSmallModel()) {
			auto p_small = AskProbability(ModelSize::SMALL, text, condition);
			auto answer = p_small ? cutoffs->Decide(*p_small) : nullopt;
			if (answer) {
				session->Count(condition, [](ConditionStats &counts) { counts.small_decided++; });
				return answer;
			}
		}
		return IsYes(AskProbability(ModelSize::LARGE, text, condition));
	}

	//! Asks both models and learns from the pair of answers. The large model's answer counts.
	optional<bool> Calibrate(Calibration &calibration, const string &text, const string &condition) {
		auto p_small = AskProbability(ModelSize::SMALL, text, condition);
		auto answer = IsYes(AskProbability(ModelSize::LARGE, text, condition));
		bool readable = p_small && answer;
		auto learned =
		    readable
		        ? calibration.Add({*p_small, *answer}, settings.calibration_rows, settings.target, settings.confidence)
		        : calibration.AddUnreadable(settings.calibration_rows, settings.target, settings.confidence);
		session->Count(condition, [&](ConditionStats &counts) {
			counts.calibration_rows += readable ? 1 : 0;
			if (learned) {
				counts.cutoffs = *learned;
			}
		});
		return answer;
	}

	Decision AskModel(ModelSize size, const string &text, const string &condition) {
		// DuckDB only checks between chunks, and a chunk can hold 2,048 calls
		context.BlockingInterruptCheck();
		calls++;
		session->Count(condition, [&](ConditionStats &counts) {
			(size == ModelSize::SMALL ? counts.small_calls : counts.large_calls)++;
		});
		Decision decision;
		auto start = std::chrono::steady_clock::now();
		auto count_time = [&]() {
			std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
			session->Count(condition, [&](ConditionStats &counts) { counts.model_seconds += elapsed.count(); });
		};
		try {
			decision.p_yes = backend->AskProbability(size, text, condition);
		} catch (...) {
			count_time();
			throw;
		}
		count_time();
		if (!decision.p_yes) {
			session->Count(condition, [](ConditionStats &counts) { counts.unreadable++; });
		}
		return decision;
	}

	string BackendName() const {
		return settings.backend == AiIfBackend::MOCK ? "mock" : "ollama";
	}

	//! What one model said
	string ModelKey(ModelSize size, const string &text, const string &condition) const {
		return DecisionCache::Key({BackendName(),
		                           size == ModelSize::SMALL ? settings.small_model : settings.large_model,
		                           to_string(PROMPT_VERSION), condition, text});
	}

	//! What the cascade made of it
	string CascadeKey(const string &text, const string &condition) const {
		return DecisionCache::Key({"cascade", BackendName(), settings.small_model, settings.large_model,
		                           Value::DOUBLE(settings.target).ToString(),
		                           Value::DOUBLE(settings.confidence).ToString(), to_string(settings.calibration_rows),
		                           to_string(PROMPT_VERSION), condition, text});
	}

	ClientContext &context;
	AiIfSettings settings;
	shared_ptr<SessionState> session;
	unique_ptr<ModelBackend> backend;
	//! Empty if the cache is turned off
	shared_ptr<DecisionCache> cache;
	//! Calls made for this chunk
	idx_t calls = 0;
};

//! DuckDB answers NULL for a NULL argument by itself, so the models only see real text and conditions
static void AiIfFunction(DataChunk &args, ExpressionState &state, Vector &result) {
	auto settings = AiIfSettings::Read(state.GetContext());
	auto size = settings.mode == AiIfMode::SMALL ? ModelSize::SMALL : ModelSize::LARGE;
	CachedModels models(state.GetContext(), settings);

	BinaryExecutor::Execute<string_t, string_t, bool>(
	    args.data[0], args.data[1], result, args.size(), [&](string_t text, string_t condition) -> optional<bool> {
		    return models.AnswerRow(condition.GetString(), [&]() {
			    if (settings.mode == AiIfMode::CASCADE) {
				    return models.AskCascade(text.GetString(), condition.GetString());
			    }
			    return IsYes(models.AskProbability(size, text.GetString(), condition.GetString()));
		    });
	    });
}

//! The small model's probability of yes, whatever the mode
static void AiIfProbFunction(DataChunk &args, ExpressionState &state, Vector &result) {
	CachedModels models(state.GetContext(), AiIfSettings::Read(state.GetContext()));

	BinaryExecutor::Execute<string_t, string_t, double>(
	    args.data[0], args.data[1], result, args.size(), [&](string_t text, string_t condition) {
		    return models.AnswerRow(condition.GetString(), [&]() {
			    return models.AskProbability(ModelSize::SMALL, text.GetString(), condition.GetString());
		    });
	    });
}

//! Shows tests how a reply from Ollama is read
static void DebugPYesFunction(DataChunk &args, ExpressionState &state, Vector &result) {
	UnaryExecutor::Execute<string_t, double>(args.data[0], result, args.size(),
	                                         [](string_t reply) { return ParseYesProbability(reply.GetString()); });
}

//! Shows tests the request that Ollama gets
static void DebugRequestFunction(DataChunk &args, ExpressionState &state, Vector &result) {
	TernaryExecutor::Execute<string_t, string_t, string_t, string_t>(
	    args.data[0], args.data[1], args.data[2], result, [&](string_t model, string_t text, string_t condition) {
		    return StringVector::AddString(result,
		                                   BuildRequest(model.GetString(), text.GetString(), condition.GetString()));
	    });
}

//! Puts the call behind DuckDB's barrier, so the filters next to it run first and remove rows before they cost a call
static unique_ptr<Expression> RunAfterOtherFilters(FunctionBindExpressionInput &input) {
	return ExpressionBarrier::Wrap(
	    make_uniq<BoundFunctionExpression>(input.bound_function, std::move(input.children), nullptr));
}

static void RegisterModelFunction(ExtensionLoader &loader, const char *name, LogicalType return_type,
                                  scalar_function_t function) {
	ScalarFunction model_function(name, {{"text", LogicalType::VARCHAR}, {"condition", LogicalType::VARCHAR}},
	                              std::move(return_type), std::move(function));
	// A model call can time out. Without this DuckDB reports that as an internal error.
	model_function.SetFallible();
	// DuckDB works out any other call on constants while it plans, and tries a failing one several times.
	model_function.SetStability(FunctionStability::VOLATILE);
	model_function.SetBindExpressionCallback(RunAfterOtherFilters);
	loader.RegisterFunction(std::move(model_function));
}

void RegisterAiIfFunctions(ExtensionLoader &loader) {
	RegisterModelFunction(loader, "ai_if", LogicalType::BOOLEAN, AiIfFunction);
	RegisterModelFunction(loader, "ai_if_prob", LogicalType::DOUBLE, AiIfProbFunction);

	ScalarFunction debug_p_yes("ai_if_debug_p_yes", {{"reply", LogicalType::VARCHAR}}, LogicalType::DOUBLE,
	                           DebugPYesFunction);
	debug_p_yes.SetFallible();
	loader.RegisterFunction(std::move(debug_p_yes));

	ScalarFunction debug_request(
	    "ai_if_debug_request",
	    {{"model", LogicalType::VARCHAR}, {"text", LogicalType::VARCHAR}, {"condition", LogicalType::VARCHAR}},
	    LogicalType::VARCHAR, DebugRequestFunction);
	debug_request.SetFallible();
	loader.RegisterFunction(std::move(debug_request));
}

} // namespace duckdb
