#define DUCKDB_EXTENSION_MAIN

#include "ai_if_extension.hpp"

namespace duckdb {

// Functions and settings are registered here, starting in Phase 2.
static void LoadInternal(ExtensionLoader &loader) {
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
