#include "ollama_backend.hpp"

#include "duckdb/common/string_util.hpp"
#include "httplib.hpp"
#include "yyjson.hpp"

#include <cmath>

using namespace duckdb_yyjson; // NOLINT

namespace duckdb {

//! Seconds to wait for a connection, and for a reply. Loading a large model into memory can take a while.
static constexpr time_t CONNECT_TIMEOUT = 5;
static constexpr time_t REPLY_TIMEOUT = 120;

struct JsonDocDeleter {
	void operator()(yyjson_doc *doc) const {
		yyjson_doc_free(doc);
	}
	void operator()(yyjson_mut_doc *doc) const {
		yyjson_mut_doc_free(doc);
	}
};

static void AddMessage(yyjson_mut_doc *doc, yyjson_mut_val *messages, const char *role, const string &content) {
	auto message = yyjson_mut_arr_add_obj(doc, messages);
	yyjson_mut_obj_add_str(doc, message, "role", role);
	yyjson_mut_obj_add_strncpy(doc, message, "content", content.c_str(), content.size());
}

string BuildRequest(const string &model, const string &text, const string &condition) {
	std::unique_ptr<yyjson_mut_doc, JsonDocDeleter> doc(yyjson_mut_doc_new(nullptr));
	auto root = yyjson_mut_obj(doc.get());
	yyjson_mut_doc_set_root(doc.get(), root);
	yyjson_mut_obj_add_strncpy(doc.get(), root, "model", model.c_str(), model.size());
	auto messages = yyjson_mut_obj_add_arr(doc.get(), root, "messages");
	AddMessage(doc.get(), messages, "system", "Answer with exactly one word: yes or no.");
	AddMessage(doc.get(), messages, "user",
	           "Condition: " + condition + "\nText: " + text + "\nDoes the condition hold for the text?");
	yyjson_mut_obj_add_bool(doc.get(), root, "stream", false);
	yyjson_mut_obj_add_bool(doc.get(), root, "think", false);
	// Otherwise Ollama shortens a text that is too long and answers from what is left, without saying so
	yyjson_mut_obj_add_bool(doc.get(), root, "truncate", false);
	auto options = yyjson_mut_obj_add_obj(doc.get(), root, "options");
	yyjson_mut_obj_add_int(doc.get(), options, "temperature", 0);
	yyjson_mut_obj_add_int(doc.get(), options, "num_predict", 1);
	yyjson_mut_obj_add_bool(doc.get(), root, "logprobs", true);
	yyjson_mut_obj_add_int(doc.get(), root, "top_logprobs", 10);

	size_t length;
	std::unique_ptr<char, decltype(&free)> json(yyjson_mut_write(doc.get(), YYJSON_WRITE_NOFLAG, &length), free);
	if (!json) {
		throw InvalidInputException("ai_if could not write the request as JSON. Is the text valid UTF-8?");
	}
	return string(json.get(), length);
}

optional<double> ParseYesProbability(const string &reply) {
	std::unique_ptr<yyjson_doc, JsonDocDeleter> doc(yyjson_read(reply.c_str(), reply.size(), YYJSON_READ_NOFLAG));
	if (!doc) {
		throw IOException("the reply is not JSON");
	}
	auto logprobs = yyjson_obj_get(yyjson_doc_get_root(doc.get()), "logprobs");
	if (!yyjson_is_arr(logprobs)) {
		throw IOException("no log probabilities in the reply. ai_if needs Ollama 0.12.11 or later");
	}

	double yes = 0;
	double no = 0;
	auto candidates = yyjson_obj_get(yyjson_arr_get_first(logprobs), "top_logprobs");
	size_t index, count;
	yyjson_val *candidate;
	yyjson_arr_foreach(candidates, index, count, candidate) {
		auto token_json = yyjson_obj_get(candidate, "token");
		auto logprob_json = yyjson_obj_get(candidate, "logprob");
		if (!yyjson_is_str(token_json) || !yyjson_is_num(logprob_json)) {
			continue;
		}
		string token(yyjson_get_str(token_json), yyjson_get_len(token_json));
		StringUtil::Trim(token);
		auto probability = std::exp(yyjson_get_num(logprob_json));
		if (StringUtil::CIEquals(token, "yes")) {
			yes += probability;
		} else if (StringUtil::CIEquals(token, "no")) {
			no += probability;
		}
	}
	if (yes + no == 0) {
		return nullopt;
	}
	return yes / (yes + no);
}

//! The message in Ollama's {"error": "..."} body, or the whole body if it has another shape
static string ErrorMessage(const string &body) {
	std::unique_ptr<yyjson_doc, JsonDocDeleter> doc(yyjson_read(body.c_str(), body.size(), YYJSON_READ_NOFLAG));
	auto error = doc ? yyjson_obj_get(yyjson_doc_get_root(doc.get()), "error") : nullptr;
	return yyjson_is_str(error) ? yyjson_get_str(error) : body;
}

//! Sends one request at a time. Each DuckDB thread makes its own, so the connection is never shared.
class OllamaBackend : public ModelBackend {
public:
	explicit OllamaBackend(const AiIfSettings &settings_p) : settings(settings_p), client(settings.url) {
		client.set_keep_alive(true);
		client.set_connection_timeout(CONNECT_TIMEOUT);
		client.set_read_timeout(REPLY_TIMEOUT);
	}

	optional<double> AskProbability(ModelSize size, const string &text, const string &condition) override {
		auto &model = size == ModelSize::SMALL ? settings.small_model : settings.large_model;
		auto reply = client.Post("/api/chat", BuildRequest(model, text, condition), "application/json");
		if (!reply) {
			throw IOException("ai_if got no answer from model %s at %s (%s). Is Ollama running?", model, settings.url,
			                  duckdb_httplib::to_string(reply.error()));
		}
		if (reply->status != 200) {
			throw IOException("ai_if got HTTP status %d from model %s at %s: %s", reply->status, model, settings.url,
			                  ErrorMessage(reply->body));
		}
		try {
			return ParseYesProbability(reply->body);
		} catch (std::exception &ex) {
			throw IOException("ai_if could not read the answer of model %s at %s: %s", model, settings.url,
			                  ErrorData(ex).RawMessage());
		}
	}

private:
	AiIfSettings settings;
	duckdb_httplib::Client client;
};

unique_ptr<ModelBackend> CreateOllamaBackend(const AiIfSettings &settings) {
	return make_uniq<OllamaBackend>(settings);
}

} // namespace duckdb
