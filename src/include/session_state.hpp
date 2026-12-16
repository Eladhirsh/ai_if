#pragma once

#include "duckdb.hpp"
#include "duckdb/common/map.hpp"
#include "duckdb/common/mutex.hpp"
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

	//! A copy of the counts, sorted by condition
	map<string, ConditionStats> Stats();
	void ResetStats();

private:
	mutex lock;
	map<string, ConditionStats> stats;
};

//! ai_if_stats and ai_if_reset_stats
void RegisterStatsFunctions(ExtensionLoader &loader);

} // namespace duckdb
