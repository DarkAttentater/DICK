#pragma once

#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

namespace dick
{
	// 1.0.1: body piercings from mods, many of which never say "piercing" (Nipple Bars, Clit Ring, Belly Ring, Door Knockers).
	// Earrings, circlets, amulets, necklaces and finger rings keep their own type.
	inline bool IsBodyPiercing(std::string_view a_editorId, std::string_view a_name, std::string_view a_plugin, std::uint32_t a_slotMask)
	{
		const auto low = [](std::string_view a_text) {
			std::string out(a_text);
			for (auto& c : out) {
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			}
			return out;
		};
		// head, hair, body, hands, amulet, ring, feet, shield, circlet: real armor and jewelry ("Pierced Leather Armor" is not a piercing)
		for (const int slot : { 30, 31, 32, 33, 35, 36, 37, 39, 42 }) {
			if (a_slotMask & (1u << (slot - 30))) {
				return false;
			}
		}
		const auto name = low(a_name), id = low(a_editorId), plugin = low(a_plugin);
		const auto has = [&](std::string_view a_word) { return name.find(a_word) != std::string::npos || id.find(a_word) != std::string::npos; };
		// "Ebony Medallion Piercings" is a piercing, whatever else its name mentions
		if (name.find("piercings") != std::string::npos) {
			return true;
		}
		for (const std::string_view word : { "earring", "circlet", "amulet", "necklace", "medallion" }) {
			if (has(word)) {
				return false;
			}
		}
		if (plugin.find("pierc") != std::string::npos) {
			return true;
		}
		for (const std::string_view word : { "piercing", "nipple", "navel", "belly ring", "belly button", "bellybar", "belly bar",
				 "labia", "septum", "barbell", "nose ring", "nose stud", "lip ring", "lip stud" }) {
			if (name.find(word) != std::string::npos) {
				return true;
			}
		}
		// "clit" only as a word start
		for (auto at = name.find("clit"); at != std::string::npos; at = name.find("clit", at + 1)) {
			if (at == 0 || !std::isalpha(static_cast<unsigned char>(name[at - 1]))) {
				return true;
			}
		}
		return false;
	}
}
