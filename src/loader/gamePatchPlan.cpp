#include "loader/gamePatchPlan.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <utility>

namespace Loader::GamePatch {

namespace {

using Json = nlohmann::json;

bool Fail(std::string* error, std::string message) {
	*error = std::move(message);
	return false;
}

bool ParseBytes(const std::string& text, std::vector<uint8_t>* bytes) {
	if (text.empty() || (text.size() % 2) != 0) {
		return false;
	}

	bytes->resize(text.size() / 2);
	for (size_t index = 0; index < bytes->size(); index++) {
		const auto pair = text.substr(index * 2, 2);
		if (!std::isxdigit(static_cast<unsigned char>(pair[0])) ||
		    !std::isxdigit(static_cast<unsigned char>(pair[1]))) {
			return false;
		}
		(*bytes)[index] = static_cast<uint8_t>(std::strtoul(pair.c_str(), nullptr, 16));
	}
	return true;
}

// A JSON string field, or false when it is missing or not a string.
bool GetString(const Json& object, const char* key, std::string* value) {
	const auto it = object.find(key);
	if (it == object.end() || !it->is_string()) {
		return false;
	}
	*value = it->get<std::string>();
	return true;
}

// "offset" of a pattern entry: a non-negative integer or a string ("0x3", "3").
bool GetMatchOffset(const Json& entry, size_t* offset) {
	const auto it = entry.find("offset");
	if (it == entry.end()) {
		*offset = 0;
		return true;
	}
	if (it->is_number_unsigned()) {
		*offset = it->get<size_t>();
		return true;
	}
	if (it->is_string()) {
		const auto text = it->get<std::string>();
		char*      end  = nullptr;
		const auto value = std::strtoull(text.c_str(), &end, 0);
		if (!text.empty() && *end == '\0') {
			*offset = static_cast<size_t>(value);
			return true;
		}
	}
	return false;
}

bool ParsePatternEntry(const Json& entry, PatternEntry* parsed, std::string* error) {
	std::string pattern_text;
	std::string patch_text;
	std::string reason = "missing or not a string";
	if (!GetString(entry, "pattern", &pattern_text) ||
	    !PatternScan::ParsePattern(pattern_text, true, &parsed->pattern, &reason)) {
		return Fail(error, "invalid mod pattern: " + reason);
	}
	if (!GetString(entry, "patch", &patch_text) ||
	    !PatternScan::ParsePattern(patch_text, true, &parsed->patch, &reason)) {
		return Fail(error, "invalid mod pattern patch: " + reason);
	}
	if (!GetMatchOffset(entry, &parsed->offset) ||
	    parsed->offset + parsed->patch.Size() > parsed->pattern.Size()) {
		return Fail(error, "mod pattern patch does not fit inside its pattern");
	}
	std::string occurrences = "unique";
	GetString(entry, "occurrences", &occurrences);
	if (occurrences != "unique" && occurrences != "all") {
		return Fail(error, "mod pattern occurrences must be \"unique\" or \"all\"");
	}
	parsed->all = occurrences == "all";
	return true;
}

bool ParseLegacyWrite(const Json& entry, Write* write, std::string* error) {
	std::string offset;
	std::string off;
	std::string on;
	if (!GetString(entry, "offset", &offset) || !GetString(entry, "off", &off) ||
	    !GetString(entry, "on", &on) || !ParseBytes(off, &write->off) ||
	    !ParseBytes(on, &write->on) || write->off.size() != write->on.size()) {
		return Fail(error, "invalid mod memory bytes");
	}
	char* end              = nullptr;
	write->source_address = std::strtoull(offset.c_str(), &end, 16);
	if (offset.empty() || *end != '\0') {
		return Fail(error, "invalid mod memory offset");
	}
	return true;
}

bool LoadMod(const Json& mod, Plan* plan, std::string* error) {
	PatternMod  pattern_mod;
	std::string name;
	if (!mod.is_object() || !GetString(mod, "name", &name)) {
		return Fail(error, "mod without a name");
	}
	pattern_mod.name = name;
	bool has_writes   = false;
	const auto memory = mod.find("memory");
	if (memory != mod.end() && !memory->is_array()) {
		return Fail(error, "mod memory is not an array");
	}
	for (const auto& entry: (memory == mod.end() ? Json::array() : *memory)) {
		std::string builtin;
		if (entry.is_object() && entry.contains("pattern")) {
			PatternEntry parsed;
			if (!ParsePatternEntry(entry, &parsed, error)) {
				return false;
			}
			pattern_mod.entries.push_back(std::move(parsed));
		} else if (entry.is_object() && GetString(entry, "builtin", &builtin)) {
			pattern_mod.builtins.push_back(builtin);
		} else {
			Write write;
			if (!entry.is_object() || !ParseLegacyWrite(entry, &write, error)) {
				return Fail(error, "invalid mod memory entry");
			}
			plan->writes.push_back(std::move(write));
			has_writes = true;
		}
	}
	if (has_writes) {
		plan->mod_names.push_back(name);
	}
	if (!pattern_mod.entries.empty() || !pattern_mod.builtins.empty()) {
		plan->pattern_mods.push_back(std::move(pattern_mod));
	}
	return true;
}

bool LoadRoot(const Json& root, Plan* plan, std::string* error) {
	if (!root.is_object() || !GetString(root, "id", &plan->title_id) ||
	    !GetString(root, "process", &plan->process) || !root.contains("mods") ||
	    !root["mods"].is_array()) {
		return Fail(error, "expected a GoldHEN-style mods JSON file");
	}
	// "version" is optional: pattern mods work on any build, a missing or "*" version accepts all.
	GetString(root, "version", &plan->version);

	for (const auto& mod: root["mods"]) {
		const auto enabled = mod.is_object() ? mod.find("enabled") : mod.end();
		if (enabled != mod.end() && enabled->is_boolean() && !enabled->get<bool>()) {
			continue;
		}
		if (!LoadMod(mod, plan, error)) {
			return false;
		}
	}
	return true;
}

} // namespace

bool ParsePlan(std::string_view text, Plan* plan, std::string* error) {
	const auto root = Json::parse(text, nullptr, false);
	return LoadRoot(root, plan, error);
}

bool LoadPlan(const std::filesystem::path& path, Plan* plan, std::string* error) {
	std::ifstream file(path, std::ios::binary);
	if (!file) {
		return Fail(error, "could not read cheat file");
	}
	const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	return ParsePlan(text, plan, error);
}

} // namespace Loader::GamePatch
