#include "ai_if_settings.hpp"

#include "cascade.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/main/config.hpp"
#include "duckdb/main/extension/extension_loader.hpp"

#include <regex>

namespace duckdb {

//! Lower-cases the new value and checks that it is one of the allowed ones
static void CheckChoice(const string &name, const vector<string> &allowed, Value &parameter) {
	if (!parameter.IsNull()) {
		auto choice = StringUtil::Lower(parameter.ToString());
		for (auto &value : allowed) {
			if (choice == value) {
				parameter = Value(choice);
				return;
			}
		}
	}
	throw InvalidInputException("%s must be one of: %s", name, StringUtil::Join(allowed, ", "));
}

static void CheckBackend(ClientContext &, SetScope, Value &parameter) {
	CheckChoice("ai_if_backend", {"ollama", "mock"}, parameter);
}

static void CheckMode(ClientContext &, SetScope, Value &parameter) {
	CheckChoice("ai_if_mode", {"small", "large", "cascade"}, parameter);
}

static void CheckTarget(ClientContext &, SetScope, Value &parameter) {
	if (parameter.IsNull() || !(parameter.GetValue<double>() >= 0.5 && parameter.GetValue<double>() <= 1)) {
		throw InvalidInputException("ai_if_target must be between 0.5 and 1");
	}
}

static void CheckConfidence(ClientContext &, SetScope, Value &parameter) {
	if (parameter.IsNull() || !(parameter.GetValue<double>() >= 0.5 && parameter.GetValue<double>() < 1)) {
		throw InvalidInputException("ai_if_confidence must be at least 0.5 and below 1");
	}
}

static void CheckCalibrationRows(ClientContext &, SetScope, Value &parameter) {
	if (parameter.IsNull() || parameter.GetValue<int64_t>() < int64_t(MIN_SUPPORT)) {
		throw InvalidInputException("ai_if_calibration_rows must be at least %d", MIN_SUPPORT);
	}
}

static void CheckCache(ClientContext &, SetScope, Value &parameter) {
	if (parameter.IsNull()) {
		throw InvalidInputException("ai_if_cache must be true or false");
	}
}

static void CheckCachePath(ClientContext &, SetScope, Value &parameter) {
	if (parameter.IsNull() || parameter.ToString().empty()) {
		throw InvalidInputException("ai_if_cache_path needs a file name. To work without one, SET ai_if_cache = false");
	}
}

static void CheckUrl(ClientContext &, SetScope, Value &parameter) {
	// http://, a name or a bracketed IPv6 address, an optional port, and at most one slash
	static const std::regex URL(R"(http://([A-Za-z0-9._-]+|\[[0-9A-Fa-f:.]+\])(:([0-9]{1,5}))?/?)");
	std::smatch match;
	auto url = parameter.IsNull() ? "" : parameter.ToString();
	if (std::regex_match(url, match, URL)) {
		auto port = match[3].matched ? std::stoi(match[3].str()) : 80;
		if (port >= 1 && port <= 65535) {
			return;
		}
	}
	throw InvalidInputException("ai_if_url must look like http://localhost:11434, with no path");
}

void AiIfSettings::Register(ExtensionLoader &loader) {
	auto &config = DBConfig::GetConfig(loader.GetDatabaseInstance());
	config.AddExtensionOption("ai_if_backend", "Who answers ai_if: 'ollama', or 'mock' for tests", LogicalType::VARCHAR,
	                          Value("ollama"), CheckBackend);
	config.AddExtensionOption("ai_if_url", "Address of the Ollama server", LogicalType::VARCHAR,
	                          Value("http://localhost:11434"), CheckUrl);
	config.AddExtensionOption("ai_if_mode", "Which models answer ai_if: 'small', 'large' or 'cascade'",
	                          LogicalType::VARCHAR, Value("cascade"), CheckMode);
	config.AddExtensionOption("ai_if_small_model", "The cheap model", LogicalType::VARCHAR, Value("qwen2.5:0.5b"));
	config.AddExtensionOption("ai_if_large_model", "The reference model", LogicalType::VARCHAR, Value("qwen2.5:7b"));
	config.AddExtensionOption("ai_if_target", "How often the small model must agree with the large one to be trusted",
	                          LogicalType::DOUBLE, Value::DOUBLE(0.95), CheckTarget);
	config.AddExtensionOption("ai_if_confidence",
	                          "How sure the cascade must be that the small model meets the target. 0.5 trusts the plain "
	                          "share of agreement.",
	                          LogicalType::DOUBLE, Value::DOUBLE(0.5), CheckConfidence);
	config.AddExtensionOption("ai_if_calibration_rows",
	                          "How many rows both models answer before the small one can be trusted",
	                          LogicalType::BIGINT, Value::BIGINT(64), CheckCalibrationRows);
	config.AddExtensionOption("ai_if_cache", "Remember what the models said, and do not ask again",
	                          LogicalType::BOOLEAN, Value::BOOLEAN(true), CheckCache);
	config.AddExtensionOption("ai_if_cache_path", "The file that keeps what the models said", LogicalType::VARCHAR,
	                          Value(".ai_if_cache.jsonl"), CheckCachePath);
}

static Value ReadValue(ClientContext &context, const string &name) {
	Value value;
	if (!context.TryGetCurrentSetting(Identifier(name), value) || value.IsNull()) {
		throw InvalidInputException("The setting %s has no value", name);
	}
	return value;
}

static string ReadString(ClientContext &context, const string &name) {
	return ReadValue(context, name).ToString();
}

AiIfSettings AiIfSettings::Read(ClientContext &context) {
	AiIfSettings settings;
	settings.backend = ReadString(context, "ai_if_backend") == "mock" ? AiIfBackend::MOCK : AiIfBackend::OLLAMA;
	settings.url = ReadString(context, "ai_if_url");
	auto mode = ReadString(context, "ai_if_mode");
	settings.mode = mode == "small" ? AiIfMode::SMALL : mode == "large" ? AiIfMode::LARGE : AiIfMode::CASCADE;
	settings.small_model = ReadString(context, "ai_if_small_model");
	settings.large_model = ReadString(context, "ai_if_large_model");
	settings.target = ReadValue(context, "ai_if_target").GetValue<double>();
	settings.confidence = ReadValue(context, "ai_if_confidence").GetValue<double>();
	settings.calibration_rows = ReadValue(context, "ai_if_calibration_rows").GetValue<idx_t>();
	settings.use_cache = BooleanValue::Get(ReadValue(context, "ai_if_cache"));
	settings.cache_path = ReadString(context, "ai_if_cache_path");
	return settings;
}

} // namespace duckdb
