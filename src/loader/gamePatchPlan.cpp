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

bool GetSigned(const Json& entry, const char* key, int64_t fallback, int64_t* value) {
	const auto it = entry.find(key);
	if (it == entry.end()) {
		*value = fallback;
		return true;
	}
	if (it->is_number_integer()) {
		*value = it->get<int64_t>();
		return true;
	}
	if (it->is_string()) {
		const auto text   = it->get<std::string>();
		char*      end    = nullptr;
		const auto number = std::strtoll(text.c_str(), &end, 0);
		if (!text.empty() && *end == '\0') {
			*value = number;
			return true;
		}
	}
	return false;
}

bool GetBytesPattern(const Json& entry, const char* key, bool required,
                     PatternScan::Pattern* pattern, std::string* error) {
	std::string text;
	if (!GetString(entry, key, &text)) {
		return !required || Fail(error, std::string("runtime patch needs \"") + key + "\"");
	}
	std::string reason;
	return PatternScan::ParsePattern(text, true, pattern, &reason) ||
	       Fail(error, std::string("invalid runtime patch ") + key + ": " + reason);
}

bool GetCount(const Json& entry, const char* key, int64_t fallback, int64_t min, int64_t max,
              int64_t* value, std::string* error) {
	return (GetSigned(entry, key, fallback, value) && *value >= min && *value <= max) ||
	       Fail(error, std::string("runtime patch ") + key + " is out of range");
}

bool ParseRuntimeChain(const Json& entry, GuestPoke::RuntimePatch* patch, std::string* error) {
	std::string              base;
	std::vector<std::string> steps;
	if (!GetString(entry, "base", &base)) {
		return Fail(error, "runtime chain patch needs \"base\"");
	}
	const auto list = entry.find("steps");
	if (list != entry.end()) {
		if (!list->is_array()) {
			return Fail(error, "runtime chain steps must be an array of strings");
		}
		for (const auto& step: *list) {
			if (!step.is_string()) {
				return Fail(error, "runtime chain steps must be an array of strings");
			}
			steps.push_back(step.get<std::string>());
		}
	}
	return GuestPoke::ParseChain(base, steps, &patch->chain, error);
}

bool ParseRuntimeScan(const Json& entry, GuestPoke::RuntimePatch* patch, std::string* error) {
	int64_t align = 1;
	int64_t hits  = 4096;
	if (!GetBytesPattern(entry, "pattern", true, &patch->pattern, error) ||
	    !GetCount(entry, "align", 1, 1, 0x4000, &align, error) ||
	    !GetCount(entry, "max_hits", 4096, 1, 65536, &hits, error)) {
		return false;
	}
	patch->align    = static_cast<size_t>(align);
	patch->max_hits = static_cast<size_t>(hits);
	const auto range = entry.find("range");
	if (range != entry.end()) {
		int64_t lo = 0;
		int64_t hi = 0;
		if (!range->is_array() || range->size() != 2 ||
		    !GetSigned(Json {{"v", (*range)[0]}}, "v", 0, &lo) ||
		    !GetSigned(Json {{"v", (*range)[1]}}, "v", 0, &hi) || lo < 0 || hi <= lo) {
			return Fail(error, "runtime patch range must be [\"lo\", \"hi\"]");
		}
		patch->lo = static_cast<uint64_t>(lo);
		patch->hi = static_cast<uint64_t>(hi);
	}
	if (patch->lo < GuestPoke::kMinAddress || patch->hi > GuestPoke::kMaxAddress) {
		return Fail(error, "runtime patch range is outside the guest address space");
	}
	return true;
}

bool ParseRuntimePatch(const Json& entry, const std::string& mod_name,
                       GuestPoke::RuntimePatch* patch, std::string* error) {
	std::string mode;
	GetString(entry, "runtime", &mode);
	patch->name = mod_name;
	if (mode != "scan" && mode != "chain") {
		return Fail(error, "runtime patch type must be \"scan\" or \"chain\"");
	}
	patch->mode = mode == "scan" ? GuestPoke::RuntimePatch::Mode::Scan
	                             : GuestPoke::RuntimePatch::Mode::Chain;
	if (!GetBytesPattern(entry, "patch", true, &patch->patch, error) ||
	    !GetBytesPattern(entry, "expect", false, &patch->expect, error)) {
		return false;
	}
	if (patch->patch.Size() > GuestPoke::kMaxPatchBytes) {
		return Fail(error, "runtime patch is too long");
	}
	int64_t offset = 0;
	int64_t verify = 500;
	int64_t rescan = 15000;
	int64_t writes = 100000;
	if (!GetSigned(entry, "offset", 0, &offset)) {
		return Fail(error, "invalid runtime patch offset");
	}
	if (!GetCount(entry, "verify_ms", 500, 50, 600000, &verify, error) ||
	    !GetCount(entry, "rescan_ms", 15000, 0, 3600000, &rescan, error) ||
	    !GetCount(entry, "max_writes", 100000, 1, 100000000, &writes, error)) {
		return false;
	}
	patch->offset     = offset;
	patch->verify_ms  = static_cast<uint32_t>(verify);
	patch->rescan_ms  = static_cast<uint32_t>(rescan);
	patch->max_writes = static_cast<uint32_t>(writes);
	return patch->mode == GuestPoke::RuntimePatch::Mode::Chain
	           ? ParseRuntimeChain(entry, patch, error)
	           : ParseRuntimeScan(entry, patch, error);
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
		if (entry.is_object() && entry.contains("runtime")) {
			GuestPoke::RuntimePatch runtime;
			if (!ParseRuntimePatch(entry, name, &runtime, error)) {
				return false;
			}
			plan->runtime_patches.push_back(std::move(runtime));
		} else if (entry.is_object() && entry.contains("pattern")) {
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
