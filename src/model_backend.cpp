#include "model_backend.hpp"

#include "duckdb/common/string_util.hpp"

namespace duckdb {

//! Answers from markers in the text, so a test decides what each model says:
//!   [small=0.83]                the small model's probability of yes
//!   [large=yes] or [large=no]   the large model's answer
//!   [small=unreadable]          an answer that is neither yes nor no (also for large)
//!   [error]                     the call fails
//! Text without a marker for the model gets a yes if it contains a positive word.
class MockBackend : public ModelBackend {
public:
	optional<double> AskProbability(ModelSize size, const string &text, const string &condition) override {
		if (StringUtil::Contains(text, "[error]")) {
			throw InvalidInputException("the mock model failed");
		}
		auto marker = FindMarker(text, size == ModelSize::SMALL ? "small" : "large");
		if (marker.empty()) {
			return HasPositiveWord(text) ? 0.9 : 0.1;
		}
		if (marker == "unreadable") {
			return nullopt;
		}
		if (marker == "yes") {
			return 1.0;
		}
		if (marker == "no") {
			return 0.0;
		}
		return std::stod(marker);
	}

private:
	//! The value in [name=value], or an empty string
	static string FindMarker(const string &text, const string &name) {
		auto prefix = "[" + name + "=";
		auto start = text.find(prefix);
		if (start == string::npos) {
			return "";
		}
		start += prefix.size();
		auto end = text.find(']', start);
		return end == string::npos ? "" : text.substr(start, end - start);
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
	throw NotImplementedException("The ollama backend is not written yet");
}

} // namespace duckdb
