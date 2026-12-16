#include "session_state.hpp"

#include "duckdb/execution/expression_executor_state.hpp"
#include "duckdb/function/table_function.hpp"
#include "duckdb/main/client_context.hpp"
#include "duckdb/main/extension/extension_loader.hpp"

namespace duckdb {

shared_ptr<SessionState> SessionState::Get(ClientContext &context) {
	return context.registered_state->GetOrCreate<SessionState>("ai_if");
}

shared_ptr<Calibration> SessionState::GetCalibration(const string &condition) {
	lock_guard<mutex> guard(lock);
	auto &calibration = calibrations[condition];
	if (!calibration) {
		calibration = make_shared_ptr<Calibration>();
	}
	return calibration;
}

void SessionState::QueryBegin(ClientContext &) {
	lock_guard<mutex> guard(lock);
	calibrations.clear();
}

map<string, ConditionStats> SessionState::Stats() {
	lock_guard<mutex> guard(lock);
	return stats;
}

void SessionState::ResetStats() {
	lock_guard<mutex> guard(lock);
	stats.clear();
}

//! The counts as they were when the query started, and the next one to return
struct StatsScan : public GlobalTableFunctionState {
	map<string, ConditionStats> stats;
	map<string, ConditionStats>::const_iterator next;
};

static unique_ptr<FunctionData> BindStats(ClientContext &, TableFunctionBindInput &, vector<LogicalType> &types,
                                          vector<Identifier> &names) {
	auto add_column = [&](const char *name, LogicalType type) {
		names.emplace_back(name);
		types.push_back(std::move(type));
	};
	add_column("condition", LogicalType::VARCHAR);
	add_column("rows", LogicalType::BIGINT);
	add_column("cache_hits", LogicalType::BIGINT);
	add_column("small_calls", LogicalType::BIGINT);
	add_column("large_calls", LogicalType::BIGINT);
	add_column("unreadable", LogicalType::BIGINT);
	add_column("calibration_rows", LogicalType::BIGINT);
	add_column("small_decided", LogicalType::BIGINT);
	add_column("lo", LogicalType::DOUBLE);
	add_column("hi", LogicalType::DOUBLE);
	add_column("model_seconds", LogicalType::DOUBLE);
	return nullptr;
}

static unique_ptr<GlobalTableFunctionState> InitStats(ClientContext &context, TableFunctionInitInput &) {
	auto scan = make_uniq<StatsScan>();
	scan->stats = SessionState::Get(context)->Stats();
	scan->next = scan->stats.begin();
	return std::move(scan);
}

static void ScanStats(ClientContext &, TableFunctionInput &input, DataChunk &output) {
	auto &scan = input.global_state->Cast<StatsScan>();
	for (idx_t row = 0; row < STANDARD_VECTOR_SIZE && scan.next != scan.stats.end(); row++, ++scan.next) {
		auto &counts = scan.next->second;
		idx_t column = 0;
		output.data[column++].Append(Value(scan.next->first));
		output.data[column++].Append(Value::BIGINT(NumericCast<int64_t>(counts.rows)));
		output.data[column++].Append(Value::BIGINT(NumericCast<int64_t>(counts.cache_hits)));
		output.data[column++].Append(Value::BIGINT(NumericCast<int64_t>(counts.small_calls)));
		output.data[column++].Append(Value::BIGINT(NumericCast<int64_t>(counts.large_calls)));
		output.data[column++].Append(Value::BIGINT(NumericCast<int64_t>(counts.unreadable)));
		output.data[column++].Append(Value::BIGINT(NumericCast<int64_t>(counts.calibration_rows)));
		output.data[column++].Append(Value::BIGINT(NumericCast<int64_t>(counts.small_decided)));
		output.data[column++].Append(counts.cutoffs.lo ? Value::DOUBLE(*counts.cutoffs.lo) : Value());
		output.data[column++].Append(counts.cutoffs.hi ? Value::DOUBLE(*counts.cutoffs.hi) : Value());
		output.data[column++].Append(Value::DOUBLE(counts.model_seconds));
	}
}

static void ResetStatsFunction(DataChunk &args, ExpressionState &state, Vector &result) {
	SessionState::Get(state.GetContext())->ResetStats();
	result.Reference(Value::BOOLEAN(true), count_t(args.size()));
}

void RegisterStatsFunctions(ExtensionLoader &loader) {
	loader.RegisterFunction(TableFunction("ai_if_stats", {}, ScanStats, BindStats, InitStats));

	ScalarFunction reset_stats("ai_if_reset_stats", {}, LogicalType::BOOLEAN, ResetStatsFunction);
	// Otherwise DuckDB would reset the counts while it plans, even for EXPLAIN
	reset_stats.SetStability(FunctionStability::VOLATILE);
	loader.RegisterFunction(std::move(reset_stats));
}

} // namespace duckdb
