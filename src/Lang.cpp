// Translations (5): see Lang.h.

#include "Common.h"
#include "Lang.h"

#include <filesystem>
#include <list>
#include <unordered_map>

namespace
{
	// one loaded language; never freed, so the pointers Tr hands out stay valid
	struct Table
	{
		std::string                                      code = "en";
		std::list<std::string>                           store;
		std::unordered_map<std::string_view, const char*> map;    // English -> translation
		std::unordered_map<std::string_view, const std::string*> fmt;  // English -> translation, fields checked
		std::string                                      note;
	};

	std::atomic<Table*> g_table{ nullptr };
	std::mutex          g_setLock;

	std::filesystem::path Folder() { return Game::PluginsFolder() / "ScriptLagRecorder" / "lang"; }

	std::string Read(const std::filesystem::path& a_path)
	{
		std::ifstream f(a_path, std::ios::binary);
		return { std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
	}

	// "  key "text"" -> key, text (escapes undone); false on a broken line
	bool Line(std::string_view a_line, std::string& a_key, std::string& a_text)
	{
		std::size_t i = 0;
		while (i < a_line.size() && (a_line[i] == ' ' || a_line[i] == '\t')) ++i;
		const std::size_t k = i;
		while (i < a_line.size() && a_line[i] != ' ' && a_line[i] != '\t' && a_line[i] != '"') ++i;
		a_key = std::string(a_line.substr(k, i - k));
		while (i < a_line.size() && (a_line[i] == ' ' || a_line[i] == '\t')) ++i;
		if (i >= a_line.size() || a_line[i] != '"') return false;
		a_text.clear();
		for (++i; i < a_line.size(); ++i) {
			const char c = a_line[i];
			if (c == '"') return true;
			if (c == '\\' && i + 1 < a_line.size()) {
				const char n = a_line[++i];
				a_text += n == 'n' ? '\n' : n == 't' ? '\t' : n;
				continue;
			}
			a_text += c;
		}
		return false;
	}

	struct Parsed
	{
		std::string                                      name;
		std::vector<std::pair<std::string, std::string>> pairs;  // en, tr (tr may be empty)
		std::string                                      error;
	};

	Parsed Parse(std::string a_text)
	{
		Parsed out;
		if (a_text.starts_with("\xEF\xBB\xBF")) a_text.erase(0, 3);  // BOM (Notepad)
		std::string en, key, text;
		bool        haveEn = false;
		int         lineNo = 0;
		std::size_t pos = 0;
		while (pos <= a_text.size()) {
			auto end = a_text.find('\n', pos);
			if (end == std::string::npos) end = a_text.size();
			std::string_view line(a_text.data() + pos, end - pos);
			pos = end + 1;
			++lineNo;
			while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
			const auto first = line.find_first_not_of(" \t");
			if (first == std::string_view::npos || line[first] == '#') continue;
			if (!Line(line, key, text)) {
				if (out.error.empty()) out.error = std::format("line {}: a text in \"quotes\" was expected", lineNo);
				continue;
			}
			if (key == "language") out.name = text;
			else if (key == "en") en = text, haveEn = true;
			else if (key == "tr" && haveEn) out.pairs.emplace_back(en, text), haveEn = false;
			else if (out.error.empty()) out.error = std::format("line {}: unknown word \"{}\"", lineNo, key);
		}
		return out;
	}

	// the {} fields of a format text, in order ("{}", "{:.1f}"); {{ and }} are not fields
	std::vector<std::string> Fields(std::string_view a_text)
	{
		std::vector<std::string> out;
		for (std::size_t i = 0; i < a_text.size(); ++i) {
			if (a_text[i] == '{') {
				if (i + 1 < a_text.size() && a_text[i + 1] == '{') { ++i; continue; }
				const auto e = a_text.find('}', i);
				if (e == std::string_view::npos) { out.emplace_back("?"); break; }
				out.emplace_back(a_text.substr(i, e - i + 1));
				i = e;
			} else if (a_text[i] == '}' && i + 1 < a_text.size() && a_text[i + 1] == '}') {
				++i;
			}
		}
		return out;
	}

	Table* English()
	{
		static Table t;
		return &t;
	}

	Table* Get()
	{
		auto* t = g_table.load(std::memory_order_acquire);
		return t ? t : English();
	}
}

namespace Lang
{
	std::vector<Language> Available()
	{
		std::vector<Language> out{ { "en", "English" } };
		std::error_code       ec;
		for (const auto& e : std::filesystem::directory_iterator(Folder(), ec)) {
			if (!e.is_regular_file(ec) || e.path().extension() != ".txt") continue;
			const auto code = e.path().stem().string();
			if (code == "template" || code == "en") continue;
			auto name = Parse(Read(e.path())).name;
			out.push_back({ code, name.empty() ? code : name });
		}
		return out;
	}

	bool Set(const std::string& a_code)
	{
		std::scoped_lock l(g_setLock);
		if (a_code.empty() || a_code == "en") {
			g_table.store(English(), std::memory_order_release);
			return true;
		}
		const auto path = Folder() / (a_code + ".txt");
		std::error_code ec;
		if (!std::filesystem::exists(path, ec)) {
			logger::warn("Language {}: {} not found, English is used", a_code, path.string());
			g_table.store(English(), std::memory_order_release);
			return false;
		}
		auto* t = new Table;  // kept for the whole run (Tr's pointers point into it)
		t->code = a_code;
		const auto parsed = Parse(Read(path));
		std::size_t used = 0, bad = 0;
		for (const auto& [en, tx] : parsed.pairs) {
			if (tx.empty()) continue;
			const auto& keyText = t->store.emplace_back(en);
			const auto& trText = t->store.emplace_back(tx);
			const std::string_view key(keyText);
			t->map[key] = trText.c_str();
			if (Fields(en) == Fields(tx)) {
				t->fmt[key] = &trText;
			} else {
				++bad;
				logger::warn("Language {}: the {{}} fields differ from the English, the English is shown: \"{}\"", a_code, en);
			}
			++used;
		}
		t->note = std::format("{} texts translated", used);
		if (bad) t->note += std::format(", {} with wrong {{}} fields (English shown)", bad);
		if (!parsed.error.empty()) t->note += ", " + parsed.error;
		logger::info("Language {} ({}): {}", a_code, parsed.name, t->note);
		g_table.store(t, std::memory_order_release);
		return true;
	}

	const std::string& Current() { return Get()->code; }
	std::string        LoadNote() { return Get()->note; }

	const char* Tr(const char* a_en)
	{
		auto* t = Get();
		if (t->map.empty()) return a_en;
		const auto it = t->map.find(a_en);
		return it == t->map.end() ? a_en : it->second;
	}

	const std::string& Fmt(const char* a_en)
	{
		auto* t = Get();
		const auto it = t->fmt.find(a_en);
		if (it != t->fmt.end()) return *it->second;
		// the English itself, kept per text so the reference stays valid
		static std::mutex                                   m;
		static std::unordered_map<const char*, std::string> english;
		std::scoped_lock                                    l(m);
		auto [e, added] = english.try_emplace(a_en, a_en);
		return e->second;
	}
}
