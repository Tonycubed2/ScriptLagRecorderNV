#pragma once
// Translations (5). Every text the player sees goes through tr("English") or tf("English {}", ...). The language file
// Data\F4SE\Plugins\ScriptLagRecorder\lang\<code>.txt is read when the language is chosen (INI Language=<code>, or
// the language box in the window); English needs no file. A text the file does not have stays English, so a file
// made for an older version still works.
//
// File format (UTF-8, the same as ReSaver Plus uses):
//   language "Русский"        <- the name shown in the language box
//   # comment
//   en "Make a report"
//   tr "Создать отчёт"
// Escapes inside quotes: \n \t \" \\. An empty tr "" means not translated yet.
// For tf texts the translation must keep the same {} fields in the same order ({:.1f} stays {:.1f}); a translation
// that does not is not used (the English is shown), so a mistake in a file can never crash the game.

#include <format>
#include <string>
#include <vector>

namespace Lang
{
	struct Language
	{
		std::string code, name;  // "ru", "Русский"
	};

	std::vector<Language> Available();      // English first, then every lang\*.txt (template.txt left out)
	bool                  Set(const std::string& a_code);  // false: no such file (English is used then)
	const std::string&    Current();        // "en" for English
	std::string           LoadNote();       // "124 of 130 texts translated" or a problem with the file

	const char*        Tr(const char* a_en);         // the translation, or the English; valid for the whole run
	const std::string& Fmt(const char* a_en);        // the translation if its {} fields match the English, else the English
}

inline const char* tr(const char* a_en) { return Lang::Tr(a_en); }

template <class... Args>
std::string tf(const char* a_en, Args&&... a_args)
{
	const std::string& f = Lang::Fmt(a_en);
	try {
		return std::vformat(f, std::make_format_args(a_args...));
	} catch (const std::format_error&) {
		return std::vformat(a_en, std::make_format_args(a_args...));
	}
}
