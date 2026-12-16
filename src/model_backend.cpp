#include "model_backend.hpp"

#include "duckdb/common/operator/cast_operators.hpp"
#include "duckdb/common/string_util.hpp"
#include "ollama_backend.hpp"

#include <chrono>
#include <thread>

namespace duckdb {

//! Answers from markers in the text, so a test decides what each model says:
//!   [small=0.83]                the small model's probability of yes
//!   [large=yes] or [large=no]   the large model's answer
//!   [small=unreadable]          an answer that is neither yes nor no (also for large)
//!   [error]                     the call fails
//!   [slow]                      the call takes 10 milliseconds
//! Text without a marker for the model gets a yes if it contains a positive word.
class MockBackend : public ModelBackend {
public:
	optional<double> AskProbability(ModelSize size, const string &text, const string &condition) override {
		if (StringUtil::Contains(text, "[error]")) {
			throw InvalidInputException("the mock model failed");
		}
		if (StringUtil::Contains(text, "[slow]")) {
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		auto marker = FindMarker(text, size == ModelSize::SMALL ? "small" : "large");
		if (!marker) {
			return HasPositiveWord(text) ? 0.9 : 0.1;
		}
		if (*marker == "unreadable") {
			return nullopt;
		}
		if (*marker == "yes") {
			return 1.0;
		}
		if (*marker == "no") {
			return 0.0;
		}
		double p_yes;
		if (!TryCast::Operation<string_t, double>(string_t(*marker), p_yes) || !(p_yes >= 0 && p_yes <= 1)) {
			throw InvalidInputException("the mock does not understand the marker value '%s'", *marker);
		}
		return p_yes;
	}

private:
	//! The value in [name=value], if the text has that marker
	static optional<string> FindMarker(const string &text, const string &name) {
		auto prefix = "[" + name + "=";
		auto start = text.find(prefix);
		if (start == string::npos) {
			return nullopt;
		}
		start += prefix.size();
		auto end = text.find(']', start);
		if (end == string::npos) {
			return nullopt;
		}
		return text.substr(start, end - start);
	}

	static bool HasPositiveWord(const string &text) {
		static const unordered_set<string> POSITIVE_WORDS = {"amazing", "excellent", "good", "great",
		                                                     "love",    "loved",     "best", "perfect"};
		string word;
		// The extra space ends the last word
		for (auto c : StringUtil::Lower(text) + " ") {
			if (c >= 'a' && c <= 'z') {
				word += c;
				continue;
			}
			if (POSITIVE_WORDS.count(word)) {
				return true;
			}
			word.clear();
		}
		return false;
	}
};

unique_ptr<ModelBackend> ModelBackend::Create(const AiIfSettings &settings) {
	if (settings.backend == AiIfBackend::MOCK) {
		return make_uniq<MockBackend>();
	}
	return CreateOllamaBackend(settings);
}

} // namespace duckdb
