#pragma once

#include "duckdb.hpp"
#include "duckdb/common/mutex.hpp"
#include "duckdb/common/optional.hpp"
#include "duckdb/common/unordered_map.hpp"
#include "duckdb/storage/object_cache.hpp"

namespace duckdb {

//! What a model said about one text
struct Decision {
	//! The probability of yes, or nothing if the answer was neither yes nor no
	optional<double> p_yes;
};

//! Remembers what the models said, so that no question is asked twice. All connections to a database share it.
class DecisionCache : public ObjectCacheEntry {
public:
	static shared_ptr<DecisionCache> Get(ClientContext &context);

	//! A hash of everything that a decision depends on
	static string Key(const vector<string> &parts);

	optional<Decision> Find(const string &key);
	//! Keeps the decision and returns it. If another thread was first, its decision stays and is returned instead, so
	//! that equal rows get equal answers.
	Decision Remember(const string &key, const Decision &decision);

	static string ObjectType() {
		return "ai_if_decision_cache";
	}
	string GetObjectType() override {
		return ObjectType();
	}
	//! No size means that DuckDB never throws the cache away to free memory
	optional_idx GetEstimatedCacheMemory() const override {
		return optional_idx();
	}

private:
	mutex lock;
	unordered_map<string, Decision> decisions;
};

} // namespace duckdb
