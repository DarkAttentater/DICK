#pragma once
// Type column of the Active Effects list: works out what kind of thing an effect comes from (Blessing, Racial, Faith, Skill Perk, ...)
// from the facts of its source, so it works in any load order. The game layer fills the facts (spell type, defining plugin, whether a
// perk or the race grants it); this file turns them into a short label. Extra labels for mods can be added in a JSON file.

#include <string>
#include <string_view>
#include <vector>

#include "dick_fx/Facts.h"

namespace dick::fx
{
	// One "if the source looks like this, call it that" entry for abilities and spells (not for potions, enchantments and so on).
	// All text is compared case-insensitively. A rule matches when every condition it has is true; empty conditions are ignored.
	struct TypeRule
	{
		std::string              type;
		std::vector<std::string> plugin;        // plugin file name contains any of these
		std::string              pluginRegex;   // ECMAScript regex on the plugin file name
		std::vector<std::string> nameStarts;    // source name starts with any of these
		std::vector<std::string> nameContains;  // source name contains any of these
		std::string              nameRegex;     // ECMAScript regex on the source name
	};

	struct TypeRules
	{
		std::vector<TypeRule> rules;
	};

	// Built-in rules (Wintersun faiths, shrine blessings, standing stones, curses, Creation Club).
	[[nodiscard]] TypeRules DefaultTypeRules();

	// Parses a rules file: { "types": [ { "type": "Faith", "plugin": ["wintersun"], "nameStarts": [...], "nameContains": [...],
	// "pluginRegex": "...", "nameRegex": "..." } ] }. On a syntax error returns an empty set and fills a_error.
	[[nodiscard]] TypeRules ParseTypeRules(std::string_view a_json, std::string& a_error);

	// File rules first (so a user can override), then the built-in ones.
	[[nodiscard]] TypeRules Combine(const TypeRules& a_first, const TypeRules& a_second);

	// Short label for the Type column. Never empty.
	[[nodiscard]] std::string ClassifyType(const Facts& a_facts, const TypeRules& a_rules);
}
