#pragma once

#include <cctype>
#include <string>
#include <string_view>

namespace dick
{
	// 1.0.1: the game does not reliably flag notes, and OCF no longer keywords them, so they are recognised by editor ID or name.
	inline bool HasWord(std::string_view a_text, std::string_view a_word)
	{
		std::string low(a_text);
		for (auto& c : low) {
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		const auto letter = [&](std::size_t a_at) { return a_at < low.size() && std::isalpha(static_cast<unsigned char>(low[a_at])); };
		for (auto at = low.find(a_word); at != std::string::npos; at = low.find(a_word, at + 1)) {
			if ((at == 0 || !letter(at - 1)) && !letter(at + a_word.size())) {
				return true;
			}
		}
		return false;
	}

	// a_editorId may be empty (no po3 Tweaks); names only match whole words
	inline bool IsNoteName(std::string_view a_editorId, std::string_view a_name)
	{
		// vanilla bound books are "Book1Cheap...", "Book4Rare...": volumes of letters or notes are still books
		if (a_editorId.size() > 4 && a_editorId.substr(0, 4) == "Book" && std::isdigit(static_cast<unsigned char>(a_editorId[4]))) {
			return false;
		}
		if (a_editorId.find("Notebook") == std::string_view::npos) {
			for (const std::string_view part : { "Note", "Letter", "Orders" }) {
				if (a_editorId.find(part) != std::string_view::npos) {
					return true;
				}
			}
		}
		return HasWord(a_name, "note") || HasWord(a_name, "letter") || HasWord(a_name, "orders");
	}

	inline bool IsJournalName(std::string_view a_editorId, std::string_view a_name)
	{
		return a_editorId.find("Journal") != std::string_view::npos || HasWord(a_name, "journal");
	}
}
