#define DUCKDB_EXTENSION_MAIN

#include "ai_if_extension.hpp"

#include "ai_if_function.hpp"
#include "ai_if_settings.hpp"
#include "decision_cache.hpp"
#include "session_state.hpp"

namespace duckdb {

static void LoadInternal(ExtensionLoader &loader) {
	AiIfSettings::Register(loader);
	RegisterAiIfFunctions(loader);
	RegisterCacheFunctions(loader);
	RegisterStatsFunctions(loader);
}

void AiIfExtension::Load(ExtensionLoader &loader) {
	LoadInternal(loader);
}

std::string AiIfExtension::Name() {
	return "ai_if";
}

std::string AiIfExtension::Version() const {
#ifdef EXT_VERSION_AI_IF
	return EXT_VERSION_AI_IF;
#else
	return "";
#endif
}

} // namespace duckdb

extern "C" {

DUCKDB_CPP_EXTENSION_ENTRY(ai_if, loader) {
	duckdb::LoadInternal(loader);
}
}
