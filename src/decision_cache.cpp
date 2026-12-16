#include "decision_cache.hpp"

#include "ai_if_settings.hpp"
#include "duckdb/common/file_system.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/execution/expression_executor_state.hpp"
#include "duckdb/main/extension/extension_loader.hpp"
#include "json_doc.hpp"
#include "mbedtls_wrapper.hpp"

using namespace duckdb_yyjson; // NOLINT

namespace duckdb {

static string WriteLine(const string &key, const Decision &decision) {
	MutableJsonDoc doc(yyjson_mut_doc_new(nullptr));
	auto root = yyjson_mut_obj(doc.get());
	yyjson_mut_doc_set_root(doc.get(), root);
	yyjson_mut_obj_add_str(doc.get(), root, "key", key.c_str());
	if (decision.p_yes) {
		yyjson_mut_obj_add_real(doc.get(), root, "p_yes", *decision.p_yes);
	} else {
		yyjson_mut_obj_add_null(doc.get(), root, "p_yes");
	}
	std::unique_ptr<char, decltype(&free)> json(yyjson_mut_write(doc.get(), YYJSON_WRITE_NOFLAG, nullptr), free);
	return string(json.get()) + "\n";
}

//! Reads one line into key and decision. Returns false if the line is damaged.
static bool ReadLine(const string &line, string &key, Decision &decision) {
	JsonDoc doc(yyjson_read(line.c_str(), line.size(), YYJSON_READ_NOFLAG));
	auto root = doc ? yyjson_doc_get_root(doc.get()) : nullptr;
	auto key_json = yyjson_obj_get(root, "key");
	auto p_yes_json = yyjson_obj_get(root, "p_yes");
	if (!yyjson_is_str(key_json)) {
		return false;
	}
	key = yyjson_get_str(key_json);
	if (yyjson_is_null(p_yes_json)) {
		decision.p_yes = nullopt;
		return true;
	}
	decision.p_yes = yyjson_get_num(p_yes_json);
	return yyjson_is_num(p_yes_json) && *decision.p_yes >= 0 && *decision.p_yes <= 1;
}

//! Whether the text can be a cache: it is empty, or its first line starts the way WriteLine starts one. That line may
//! have been cut off, but not before its key.
static bool LooksLikeCache(const string &text) {
	static const string KEY_START = "{\"key\":\"";
	static const string KEY_END = "\",\"p_yes\":";
	static constexpr idx_t KEY_LENGTH = duckdb_mbedtls::MbedTlsWrapper::SHA256_HASH_LENGTH_TEXT;

	if (text.empty()) {
		return true;
	}
	auto line = text.substr(0, text.find('\n'));
	if (!StringUtil::StartsWith(line, KEY_START)) {
		return false;
	}
	auto rest = line.substr(KEY_START.size());
	auto key = rest.substr(0, KEY_LENGTH);
	if (key.find_first_not_of("0123456789abcdef") != string::npos) {
		return false;
	}
	rest = rest.substr(key.size());
	return StringUtil::StartsWith(rest, KEY_END) || StringUtil::StartsWith(KEY_END, rest);
}

//! Adds the way out to an error about the file
static IOException CannotUseFile(const std::exception &ex) {
	return IOException("ai_if cannot use its cache file: %s. Choose another with SET ai_if_cache_path, or SET "
	                   "ai_if_cache = false",
	                   ErrorData(ex).RawMessage());
}

DecisionCache::DecisionCache(string path_p) : path(std::move(path_p)) {
}

shared_ptr<DecisionCache> DecisionCache::Get(ClientContext &context, const string &path) {
	// The full path, because a relative one means another file after the working directory changes
	string full_path;
	try {
		full_path = FileSystem::GetFileSystem(context).CanonicalizePath(path);
	} catch (std::exception &ex) {
		throw CannotUseFile(ex);
	}
	auto cache = ObjectCache::GetObjectCache(context).GetOrCreateWithTypePrefix<DecisionCache>(full_path, full_path);
	lock_guard<mutex> guard(cache->lock);
	if (!cache->loaded) {
		cache->Load(context);
		cache->loaded = true;
	}
	return cache;
}

//! The whole cache file, or an empty string if there is none yet. Fails if the file is something else, so that nothing
//! is ever added to it or removed from it.
static string ReadFile(ClientContext &context, const string &path) {
	string text;
	try {
		auto file = FileSystem::GetFileSystem(context).OpenFile(path, FileFlags::FILE_FLAGS_READ |
		                                                                  FileFlags::FILE_FLAGS_NULL_IF_NOT_EXISTS);
		if (file) {
			text.resize(file->GetFileSize());
			text.resize(NumericCast<idx_t>(file->Read(&text[0], text.size())));
		}
	} catch (std::exception &ex) {
		throw CannotUseFile(ex);
	}
	if (!LooksLikeCache(text)) {
		throw InvalidInputException("%s is not an ai_if cache file. Choose another with SET ai_if_cache_path", path);
	}
	return text;
}

void DecisionCache::Load(ClientContext &context) {
	auto text = ReadFile(context, path);
	for (auto &line : StringUtil::Split(text, '\n')) {
		string key;
		Decision decision;
		if (ReadLine(line, key, decision)) {
			decisions.emplace(key, decision);
		}
	}
	// Also finds out now, before any model call, whether the file can be written. A last line that was cut off gets an
	// end, so that the next decision starts on a line of its own.
	Write(context, text.empty() || text.back() == '\n' ? "" : "\n", FileFlags::FILE_FLAGS_APPEND);
}

void DecisionCache::Write(ClientContext &context, const string &text, FileOpenFlags how) {
	try {
		auto file = FileSystem::GetFileSystem(context).OpenFile(path, FileFlags::FILE_FLAGS_WRITE |
		                                                                  FileFlags::FILE_FLAGS_FILE_CREATE | how);
		auto data = text;
		file->Write(&data[0], data.size());
	} catch (std::exception &ex) {
		throw CannotUseFile(ex);
	}
}

void DecisionCache::Clear(ClientContext &context) {
	lock_guard<mutex> guard(lock);
	// The file may have been replaced since it was loaded, so make sure again that it is ours
	ReadFile(context, path);
	// This flag empties a file that exists
	Write(context, "", FileFlags::FILE_FLAGS_FILE_CREATE_NEW);
	decisions.clear();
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

Decision DecisionCache::Remember(ClientContext &context, const string &key, const Decision &decision) {
	lock_guard<mutex> guard(lock);
	auto entry = decisions.find(key);
	if (entry != decisions.end()) {
		return entry->second;
	}
	try {
		Write(context, WriteLine(key, decision), FileFlags::FILE_FLAGS_APPEND);
	} catch (...) {
		// The line may be cut off. The next query loads the file again, which repairs that.
		loaded = false;
		throw;
	}
	decisions.emplace(key, decision);
	return decision;
}

static void ClearCacheFunction(DataChunk &args, ExpressionState &state, Vector &result) {
	auto &context = state.GetContext();
	DecisionCache::Get(context, AiIfSettings::Read(context).cache_path)->Clear(context);
	result.Reference(Value::BOOLEAN(true), count_t(args.size()));
}

void RegisterCacheFunctions(ExtensionLoader &loader) {
	ScalarFunction clear_cache("ai_if_clear_cache", {}, LogicalType::BOOLEAN, ClearCacheFunction);
	clear_cache.SetFallible();
	// Otherwise DuckDB would clear the cache while it plans, even for EXPLAIN
	clear_cache.SetStability(FunctionStability::VOLATILE);
	loader.RegisterFunction(std::move(clear_cache));
}

} // namespace duckdb
