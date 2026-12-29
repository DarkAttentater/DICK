#pragma once

#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dick
{
	// 1.0.1: many modded outfits put pieces on spare body slots (46 = cloak, 47 = backpack, others = accessory), so the slot says nothing
	// about what the piece is. For those, the type is read from the English item name. Returns "" when the slot is already meaningful or
	// the name has no type word. The result is used as the keyword DICK_Name_<result>, which DICK.json turns into type and icon.
	inline std::string_view ArmorTypeFromName(std::string_view a_name, std::uint32_t a_slotMask)
	{
		const auto slot = [a_slotMask](int a_slot) { return (a_slotMask & (1u << (a_slot - 30))) != 0; };
		// hair, hands, forearms, amulet, ring, feet, calves, shield, tail, ears: the game already labels these
		for (const int s : { 30, 31, 33, 34, 35, 36, 37, 38, 39, 40, 41, 43 }) {
			if (slot(s)) {
				return {};
			}
		}

		// Words of the name, lower case, without [tags] / (notes) and without anything from " of " on ("Ring of the Veil" is a ring).
		std::vector<std::string> words;
		std::string              word;
		int                      depth = 0;
		for (std::size_t i = 0; i <= a_name.size(); ++i) {
			const auto c = i < a_name.size() ? static_cast<unsigned char>(a_name[i]) : static_cast<unsigned char>(' ');
			if (c == '[' || c == '(') {
				++depth;
			}
			if (depth == 0 && std::isalpha(c)) {
				word += static_cast<char>(std::tolower(c));
			} else if (!word.empty()) {
				if (word == "of" && !words.empty()) {
					break;
				}
				words.push_back(std::move(word));
				word.clear();
			}
			if ((c == ']' || c == ')') && depth > 0) {
				--depth;
			}
		}

		static constexpr std::pair<std::string_view, std::string_view> kWords[] = {
			{ "bra", "Bra" }, { "brassiere", "Bra" }, { "panty", "Panties" }, { "panties", "Panties" }, { "thong", "Panties" },
			{ "stocking", "Stockings" }, { "stockings", "Stockings" }, { "socks", "Stockings" }, { "pantyhose", "Stockings" },
			{ "legging", "Pants" }, { "leggings", "Pants" }, { "pants", "Pants" }, { "trousers", "Pants" },
			{ "skirt", "Skirt" }, { "loincloth", "Skirt" }, { "glove", "Gloves" }, { "gloves", "Gloves" }, { "gauntlets", "Gloves" },
			{ "bracer", "Bracer" }, { "bracers", "Bracer" }, { "armlet", "Armlet" }, { "armlets", "Armlet" }, { "armband", "Armlet" },
			{ "shoulder", "Shoulder" }, { "shoulders", "Shoulder" }, { "pauldron", "Shoulder" }, { "pauldrons", "Shoulder" },
			{ "choker", "Choker" }, { "collar", "Choker" }, { "necklace", "Amulet" }, { "amulet", "Amulet" }, { "pendant", "Amulet" },
			{ "earring", "Earring" }, { "earrings", "Earring" }, { "ring", "Ring" }, { "rings", "Ring" },
			{ "circlet", "Circlet" }, { "tiara", "Circlet" }, { "diadem", "Circlet" },
			{ "headwear", "Head" }, { "headdress", "Head" }, { "headpiece", "Head" }, { "hat", "Head" }, { "hood", "Head" }, { "helm", "Head" }, { "helmet", "Head" },
			{ "cloak", "Cloak" }, { "cape", "Cloak" }, { "backpack", "Backpack" }, { "knapsack", "Backpack" }, { "belt", "Belt" },
			{ "mask", "Mask" }, { "tail", "Tail" },
			{ "arm", "Armlet" }, { "arms", "Armlet" }, { "leg", "Cuisses" }, { "legs", "Cuisses" }, { "thigh", "Cuisses" }, { "thighs", "Cuisses" },
			{ "thighlet", "Cuisses" }, { "thighlets", "Cuisses" }, { "cuisses", "Cuisses" }, { "ribbon", "Ribbon" }, { "ribbons", "Ribbon" }, { "wings", "Wings" }, { "piercing", "Piercing" }, { "piercings", "Piercing" },
		};
		// The last type word wins: it is the noun ("Hood Pants" are pants, "Shoulder Cape" is a cape).
		for (auto it = words.rbegin(); it != words.rend(); ++it) {
			for (const auto& [text, type] : kWords) {
				if (*it != text) {
					continue;
				}
				// The body slot holds whole outfits ("Robes with Hood"): only a bra or panties worn there is renamed.
				if (slot(32) && type != "Bra" && type != "Panties") {
					return {};
				}
				return type;
			}
		}
		return {};
	}

	// The keyword to add: the type from the name, or "Spare" for a piece that only uses spare slots (it shows as Accessory and
	// gets the accessory icon instead of the grey armor one). "" = leave the item alone.
	inline std::string_view ArmorTagFor(std::string_view a_name, std::uint32_t a_slotMask)
	{
		if (const auto type = ArmorTypeFromName(a_name, a_slotMask); !type.empty()) {
			return type;
		}
		std::uint32_t taken = (1u << 16) | (1u << 17);  // 46 cloak, 47 backpack
		for (int slot = 30; slot <= 43; ++slot) {
			taken |= 1u << (slot - 30);
		}
		return a_slotMask != 0 && (a_slotMask & taken) == 0 ? "Spare" : std::string_view{};
	}

	// armor_types.ini, the user's own corrections: one "part of an item name = Type" per line, # or ; starts a comment.
	// Matching ignores case (ASCII) and the last line that matches wins. Returns (lower-case part, type) pairs; bad lines are counted.
	using ArmorOverrides = std::vector<std::pair<std::string, std::string>>;

	inline std::string LowerAscii(std::string_view a_text)
	{
		std::string out(a_text);
		for (auto& c : out) {
			if (c >= 'A' && c <= 'Z') {
				c = static_cast<char>(c - 'A' + 'a');
			}
		}
		return out;
	}

	inline ArmorOverrides ParseArmorOverrides(std::string_view a_text, int* a_bad = nullptr)
	{
		static constexpr std::string_view kTypes[] = { "Bra", "Panties", "Stockings", "Pants", "Skirt", "Gloves", "Bracer", "Armlet", "Shoulder", "Choker",
			"Amulet", "Earring", "Ring", "Circlet", "Head", "Cloak", "Backpack", "Belt", "Mask", "Tail", "Wings", "Piercing", "Cuisses", "Ribbon", "Lingerie" };
		const auto trim = [](std::string_view a_v) {
			const auto first = a_v.find_first_not_of(" \t\r");
			return first == std::string_view::npos ? std::string_view{} : a_v.substr(first, a_v.find_last_not_of(" \t\r") - first + 1);
		};
		if (a_text.substr(0, 3) == "\xEF\xBB\xBF") {
			a_text.remove_prefix(3);
		}
		ArmorOverrides out;
		while (!a_text.empty()) {
			const auto end = a_text.find('\n');
			const auto line = trim(a_text.substr(0, end));
			a_text.remove_prefix(end == std::string_view::npos ? a_text.size() : end + 1);
			if (line.empty() || line.front() == '#' || line.front() == ';') {
				continue;
			}
			const auto  eq = line.rfind('=');
			const auto  part = eq == std::string_view::npos ? std::string_view{} : trim(line.substr(0, eq));
			std::string type = eq == std::string_view::npos ? std::string{} : LowerAscii(trim(line.substr(eq + 1)));
			type = type == "legs" ? "cuisses" : type == "accessory" ? "ribbon" : type;
			bool found = false;
			for (const auto known : kTypes) {
				if (!part.empty() && LowerAscii(known) == type) {
					out.emplace_back(LowerAscii(part), std::string(known));
					found = true;
					break;
				}
			}
			if (!found && a_bad) {
				++*a_bad;
			}
		}
		return out;
	}

	inline std::string_view ArmorOverrideFor(std::string_view a_name, const ArmorOverrides& a_overrides)
	{
		const auto name = LowerAscii(a_name);
		for (auto it = a_overrides.rbegin(); it != a_overrides.rend(); ++it) {
			if (name.find(it->first) != std::string::npos) {
				return it->second;
			}
		}
		return {};
	}
}

namespace dick
{
	// Written to SKSE/Plugins/DICK/armor_types.ini when that file does not exist. It is not part of the download, so updates leave it alone.
	inline constexpr std::string_view kArmorOverrideTemplate =
		"# DICK: your own armor types. Edit this file, save it and restart the game. DICK updates do not overwrite it.\n"
		"# One line per correction:  part of the item name = Type\n"
		"# It beats both the item's keywords and its name. Upper/lower case does not matter. If two lines match, the lower one wins.\n"
		"# Types: Bra, Panties, Stockings, Pants, Skirt, Legs, Gloves, Bracer, Armlet, Shoulder, Choker, Amulet, Earring, Ring,\n"
		"#        Circlet, Head, Cloak, Backpack, Belt, Mask, Tail, Wings, Piercing, Accessory, Lingerie\n"
		"# Only armor and clothing for now.\n"
		"#\n"
		"# Examples (remove the # in front of a line to use it):\n"
		"# Chaos Sorcerer Top 0 = Bra\n"
		"# Mulan Dress = Lingerie\n";
}
