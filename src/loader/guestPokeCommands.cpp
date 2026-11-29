#include "loader/guestPoke.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

namespace Loader::GuestPoke {

namespace {

constexpr size_t kLoggedHits = 24;

std::mutex g_command_mutex;

std::vector<std::string> Words(std::string_view text) {
	std::vector<std::string> words;
	size_t                   at = 0;
	while (at < text.size()) {
		while (at < text.size() && (text[at] == ' ' || text[at] == '\t')) {
			at++;
		}
		const auto begin = at;
		while (at < text.size() && text[at] != ' ' && text[at] != '\t') {
			at++;
		}
		if (at > begin) {
			words.emplace_back(text.substr(begin, at - begin));
		}
	}
	return words;
}

bool Number(const std::string& text, uint64_t* value) {
	char*      end = nullptr;
	const auto v   = std::strtoull(text.c_str(), &end, 16);
	if (text.empty() || *end != '\0') {
		return false;
	}
	*value = v;
	return true;
}

// "key=value" word; false when the word has another key.
bool KeyValue(const std::string& word, const char* key, std::string* value) {
	const std::string prefix = std::string(key) + "=";
	if (word.rfind(prefix, 0) != 0) {
		return false;
	}
	*value = word.substr(prefix.size());
	return true;
}

// Addresses are hex with or without 0x; a leading "-" is allowed for write offsets.
bool SignedHex(const std::string& text, int64_t* value) {
	const bool negative = !text.empty() && text[0] == '-';
	uint64_t   magnitude = 0;
	if (!Number(negative ? text.substr(1) : text, &magnitude)) {
		return false;
	}
	*value = negative ? -static_cast<int64_t>(magnitude) : static_cast<int64_t>(magnitude);
	return true;
}

void Emit(std::vector<std::string>* out, std::string line) {
	Log("%s", line.c_str());
	if (out != nullptr) {
		out->push_back(std::move(line));
	}
}

std::string Hex(uint64_t value) {
	char text[32];
	std::snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(value));
	return text;
}

// Full hit lists (the log shows only the first few): "_poke_out.txt" in the working directory,
// one "address value" line per hit (value = the 8 bytes there, for pointer scans).
void DumpHits(const std::vector<uint64_t>& hits) {
	std::FILE* file = std::fopen("_poke_out.txt", "w");
	if (file == nullptr) {
		return;
	}
	for (const auto hit: hits) {
		uint64_t value = 0;
		Read(hit, &value, sizeof(value));
		std::fprintf(file, "%llx %llx\n", static_cast<unsigned long long>(hit),
		             static_cast<unsigned long long>(value));
	}
	std::fclose(file);
}

void Peek(const std::vector<std::string>& words, std::vector<std::string>* out) {
	uint64_t address = 0;
	uint64_t length  = 64;
	if (words.empty() || !Number(words[0], &address) || (words.size() > 1 && !Number(words[1], &length))) {
		Emit(out, "peek: usage peek=<hexaddr> [hexlen]");
		return;
	}
	length = std::min<uint64_t>(length, kMaxPeekBytes);
	std::vector<uint8_t> bytes(length);
	if (!Read(address, bytes.data(), length)) {
		Emit(out, "peek " + Hex(address) + ": not readable");
		return;
	}
	for (uint64_t at = 0; at < length; at += 16) {
		std::string line = Hex(address + at) + ":";
		char        byte[4];
		for (uint64_t i = at; i < std::min(at + 16, length); i++) {
			std::snprintf(byte, sizeof(byte), " %02x", bytes[i]);
			line += byte;
		}
		Emit(out, line);
	}
}

void PokeCommand(const std::vector<std::string>& words, std::vector<std::string>* out) {
	uint64_t             address = 0;
	PatternScan::Pattern patch;
	PatternScan::Pattern expect;
	std::string          reason;
	bool                 ok = words.size() >= 2 && Number(words[0], &address) &&
	          PatternScan::ParsePattern(words[1], true, &patch, &reason);
	for (size_t index = 2; ok && index < words.size(); index++) {
		std::string value;
		ok = KeyValue(words[index], "expect", &value) &&
		     PatternScan::ParsePattern(value, true, &expect, &reason);
	}
	if (!ok) {
		Emit(out, "poke: usage poke=<hexaddr> <hexbytes, ?? keeps> [expect=<hexbytes>]");
		return;
	}
	const auto result = Poke(address, patch, expect.Size() != 0 ? &expect : nullptr);
	Emit(out, "poke " + Hex(address) + ": " + PokeResultName(result));
}

struct ScanArgs {
	PatternScan::Pattern                                   pattern;
	PatternScan::Pattern                                   expect;
	uint64_t                                               lo = kDefaultScanLo;
	uint64_t                                               hi = kDefaultScanHi;
	uint64_t                                               align = 1;
	uint64_t                                               max_hits = 4096;
	std::vector<std::pair<int64_t, PatternScan::Pattern>> writes;
};

bool ParseScanArgs(const std::vector<std::string>& words, ScanArgs* args) {
	std::string reason;
	if (words.empty() || !PatternScan::ParsePattern(words[0], true, &args->pattern, &reason)) {
		return false;
	}
	for (size_t index = 1; index < words.size(); index++) {
		std::string value;
		if (KeyValue(words[index], "lo", &value)) {
			if (!Number(value, &args->lo)) {
				return false;
			}
		} else if (KeyValue(words[index], "hi", &value)) {
			if (!Number(value, &args->hi)) {
				return false;
			}
		} else if (KeyValue(words[index], "align", &value)) {
			if (!Number(value, &args->align)) {
				return false;
			}
		} else if (KeyValue(words[index], "max", &value)) {
			if (!Number(value, &args->max_hits)) {
				return false;
			}
		} else if (KeyValue(words[index], "expect", &value)) {
			if (!PatternScan::ParsePattern(value, true, &args->expect, &reason)) {
				return false;
			}
		} else if (KeyValue(words[index], "w", &value)) {
			const auto colon = value.find(':');
			int64_t    offset = 0;
			PatternScan::Pattern patch;
			if (colon == std::string::npos || !SignedHex(value.substr(0, colon), &offset) ||
			    !PatternScan::ParsePattern(value.substr(colon + 1), true, &patch, &reason)) {
				return false;
			}
			args->writes.emplace_back(offset, std::move(patch));
		} else {
			return false;
		}
	}
	return true;
}

void ScanCommand(const std::vector<std::string>& words, std::vector<std::string>* out) {
	ScanArgs args;
	if (!ParseScanArgs(words, &args)) {
		Emit(out, "scan: usage scan=<hexpattern, ?? any> [lo=hex] [hi=hex] [align=hex] [max=hex] "
		          "[w=<+-hexoffset>:<hexbytes>]... [expect=<hexbytes>]");
		return;
	}
	const auto began = std::chrono::steady_clock::now();
	uint64_t   bytes = 0;
	const auto hits  = Scan(args.pattern, args.lo, args.hi, args.align, args.max_hits, &bytes);
	const auto took  = std::chrono::duration_cast<std::chrono::milliseconds>(
	                       std::chrono::steady_clock::now() - began)
	                       .count();
	std::string line = "scan: " + std::to_string(hits.size()) + " hit(s) in " +
	                   std::to_string(bytes >> 20) + " MiB, " + std::to_string(took) + " ms:";
	for (size_t index = 0; index < hits.size() && index < kLoggedHits; index++) {
		line += " " + Hex(hits[index]);
	}
	Emit(out, line);
	DumpHits(hits);
	size_t written = 0;
	for (const auto& [offset, patch]: args.writes) {
		for (const auto hit: hits) {
			const auto result = Poke(static_cast<uint64_t>(static_cast<int64_t>(hit) + offset),
			                         patch, args.expect.Size() != 0 ? &args.expect : nullptr);
			written += result == PokeResult::Written ? 1 : 0;
		}
	}
	if (!args.writes.empty()) {
		Emit(out, "scan: " + std::to_string(written) + " write(s) done");
	}
}

void PointerScanCommand(const std::vector<std::string>& words, std::vector<std::string>* out) {
	uint64_t value_lo = 0;
	uint64_t value_hi = 0;
	uint64_t lo       = kDefaultScanLo;
	uint64_t hi       = kDefaultScanHi;
	uint64_t max_hits = 64;
	bool     ok       = words.size() >= 2 && Number(words[0], &value_lo) && Number(words[1], &value_hi);
	for (size_t index = 2; ok && index < words.size(); index++) {
		std::string value;
		ok = (KeyValue(words[index], "lo", &value) && Number(value, &lo)) ||
		     (KeyValue(words[index], "hi", &value) && Number(value, &hi)) ||
		     (KeyValue(words[index], "max", &value) && Number(value, &max_hits));
	}
	if (!ok) {
		Emit(out, "ptrscan: usage ptrscan=<hexvaluelo> <hexvaluehi> [lo=hex] [hi=hex] [max=hex]");
		return;
	}
	const auto hits = PointerScan(value_lo, value_hi, lo, hi, max_hits);
	DumpHits(hits);
	std::string line = "ptrscan: " + std::to_string(hits.size()) + " hit(s):";
	for (size_t index = 0; index < hits.size() && index < kLoggedHits; index++) {
		line += " " + Hex(hits[index]);
	}
	Emit(out, line);
}

} // namespace

bool RunCommand(std::string_view key, std::string_view value, std::vector<std::string>* out) {
	const std::lock_guard lock(g_command_mutex);
	const auto            words = Words(value);
	if (key == "peek") {
		Peek(words, out);
	} else if (key == "poke") {
		PokeCommand(words, out);
	} else if (key == "scan") {
		ScanCommand(words, out);
	} else if (key == "ptrscan") {
		PointerScanCommand(words, out);
	} else {
		return false;
	}
	return true;
}

bool RunCommandAsync(std::string_view key, std::string_view value) {
	if (key != "peek" && key != "poke" && key != "scan" && key != "ptrscan") {
		return false;
	}
	std::thread([key = std::string(key), value = std::string(value)] {
		RunCommand(key, value, nullptr);
	}).detach();
	return true;
}

} // namespace Loader::GuestPoke
