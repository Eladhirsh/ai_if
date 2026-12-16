#pragma once

#include "duckdb.hpp"
#include "duckdb/common/file_open_flags.hpp"
#include "duckdb/common/mutex.hpp"
#include "duckdb/common/optional.hpp"
#include "duckdb/common/unordered_map.hpp"
#include "duckdb/storage/object_cache.hpp"

namespace duckdb {

class ExtensionLoader;

//! What a model said about one text
struct Decision {
	//! The probability of yes, or nothing if the answer was neither yes nor no
	optional<double> p_yes;
};

//! Remembers what the models said, so that no question is asked twice. Decisions are looked up in memory, and kept in a
//! file with one JSON object per line: {"key":"<hash>","p_yes":0.83}. All connections to a database share one cache per
//! file.
class DecisionCache : public ObjectCacheEntry {
public:
	explicit DecisionCache(string path);

	//! The cache kept in this file. Reads the file the first time, and fails if it cannot be used.
	static shared_ptr<DecisionCache> Get(ClientContext &context, const string &path);

	//! A hash of everything that a decision depends on
	static string Key(const vector<string> &parts);

	optional<Decision> Find(const string &key);
	//! Keeps the decision and returns it. If another thread was first, its decision stays and is returned instead, so
	//! that equal rows get equal answers.
	Decision Remember(ClientContext &context, const string &key, const Decision &decision);

	//! Forgets everything, in memory and in the file
	void Clear(ClientContext &context);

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
	void Load(ClientContext &context);
	void Write(ClientContext &context, const string &text, FileOpenFlags how);

	const string path;
	mutex lock;
	bool loaded = false;
	unordered_map<string, Decision> decisions;
};

//! ai_if_clear_cache
void RegisterCacheFunctions(ExtensionLoader &loader);

} // namespace duckdb
