#pragma once

#include "cascade.hpp"
#include "duckdb.hpp"
#include "duckdb/common/map.hpp"
#include "duckdb/common/mutex.hpp"
#include "duckdb/common/optional.hpp"
#include "duckdb/main/client_context_state.hpp"

namespace duckdb {

class ExtensionLoader;

//! What ai_if did for one condition
struct ConditionStats {
	//! Rows that needed an answer. A row with a NULL argument does not.
	idx_t rows = 0;
	//! Rows answered without asking a model
	idx_t cache_hits = 0;
	idx_t small_calls = 0;
	idx_t large_calls = 0;
	//! Model answers that were neither yes nor no
	idx_t unreadable = 0;
	//! Rows that both models answered, so that the cascade could learn from them
	idx_t calibration_rows = 0;
	//! Rows that the cascade left to the small model alone
	idx_t small_decided = 0;
	//! What the last query that had enough rows learned
	Cutoffs cutoffs;
	//! Time spent waiting for models, added up over all threads
	double model_seconds = 0;
};

//! What ai_if remembers for as long as a connection is open
class SessionState : public ClientContextState {
public:
	static shared_ptr<SessionState> Get(ClientContext &context);

	//! Changes the counts of one condition. DuckDB runs ai_if on several threads, so the change happens under a lock
	//! and must be quick: never call a model in it.
	template <class CHANGE>
	void Count(const string &condition, CHANGE &&change) {
		lock_guard<mutex> guard(lock);
		change(stats[condition]);
	}

	//! What the running query has learned about one condition under one set of settings, which the key stands for
	shared_ptr<Calibration> GetCalibration(const string &key);
	//! Every query learns for itself
	void QueryBegin(ClientContext &context) override;

	//! A copy of the counts, sorted by condition
	map<string, ConditionStats> Stats();
	void ResetStats();

private:
	mutex lock;
	map<string, ConditionStats> stats;
	map<string, shared_ptr<Calibration>> calibrations;
};

//! ai_if_stats and ai_if_reset_stats
void RegisterStatsFunctions(ExtensionLoader &loader);

} // namespace duckdb
