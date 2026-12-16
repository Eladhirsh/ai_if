#include "decision_cache.hpp"

#include "mbedtls_wrapper.hpp"

namespace duckdb {

shared_ptr<DecisionCache> DecisionCache::Get(ClientContext &context) {
	return ObjectCache::GetObjectCache(context).GetOrCreate<DecisionCache>(ObjectType());
}

string DecisionCache::Key(const vector<string> &parts) {
	duckdb_mbedtls::MbedTlsWrapper::SHA256State hash;
	for (auto &part : parts) {
		// The length keeps ("ab", "c") apart from ("a", "bc")
		hash.AddString(to_string(part.size()) + ":" + part);
	}
	string key(duckdb_mbedtls::MbedTlsWrapper::SHA256_HASH_LENGTH_TEXT, '\0');
	hash.FinishHex(&key[0]);
	return key;
}

optional<Decision> DecisionCache::Find(const string &key) {
	lock_guard<mutex> guard(lock);
	auto entry = decisions.find(key);
	if (entry == decisions.end()) {
		return nullopt;
	}
	return entry->second;
}

Decision DecisionCache::Remember(const string &key, const Decision &decision) {
	lock_guard<mutex> guard(lock);
	return decisions.emplace(key, decision).first->second;
}

} // namespace duckdb
