#include "dick_fx/TypeClass.h"

#include <nlohmann/json.hpp>
#include <regex>

namespace dick::fx
{
	namespace
	{
		bool StartsNoCase(std::string_view a_text, std::string_view a_prefix)
		{
			return a_text.size() >= a_prefix.size() && EqualsNoCase(a_text.substr(0, a_prefix.size()), a_prefix);
		}

		bool RegexHit(const std::string& a_pattern, std::string_view a_text)
		{
			try {
				return std::regex_search(ToLower(a_text), std::regex(ToLower(a_pattern), std::regex::ECMAScript));
			} catch (...) {
				return false;
			}
		}

		// True when at least one of a_list satisfies a_test; an empty list counts as "no condition".
		template <class F>
		bool AnyOf(const std::vector<std::string>& a_list, F a_test)
		{
			for (const auto& p : a_list) {
				if (!p.empty() && a_test(p)) {
					return true;
				}
			}
			return false;
		}

		bool Matches(const TypeRule& a_rule, const Facts& a_facts)
		{
			const auto& name = a_facts.source.name;
			const auto& plugin = a_facts.source.plugin;
			bool        any = false;
			if (!a_rule.plugin.empty()) {
				any = true;
				if (!AnyOf(a_rule.plugin, [&](const std::string& p) { return ContainsNoCase(plugin, p); })) {
					return false;
				}
			}
			if (!a_rule.pluginRegex.empty()) {
				any = true;
				if (!RegexHit(a_rule.pluginRegex, plugin)) {
					return false;
				}
			}
			if (!a_rule.nameStarts.empty()) {
				any = true;
				if (!AnyOf(a_rule.nameStarts, [&](const std::string& p) { return StartsNoCase(name, p); })) {
					return false;
				}
			}
			if (!a_rule.nameContains.empty()) {
				any = true;
				if (!AnyOf(a_rule.nameContains, [&](const std::string& p) { return ContainsNoCase(name, p); })) {
					return false;
				}
			}
			if (!a_rule.nameRegex.empty()) {
				any = true;
				if (!RegexHit(a_rule.nameRegex, name)) {
					return false;
				}
			}
			return any;
		}

		std::vector<std::string> Strings(const nlohmann::json& a_obj, const char* a_key)
		{
			std::vector<std::string> out;
			if (a_obj.contains(a_key)) {
				if (a_obj[a_key].is_string()) {
					out.push_back(a_obj[a_key].get<std::string>());
				} else if (a_obj[a_key].is_array()) {
					for (const auto& v : a_obj[a_key]) {
						if (v.is_string()) {
							out.push_back(v.get<std::string>());
						}
					}
				}
			}
			return out;
		}

		std::string Text(const nlohmann::json& a_obj, const char* a_key)
		{
			return a_obj.contains(a_key) && a_obj[a_key].is_string() ? a_obj[a_key].get<std::string>() : std::string{};
		}
	}

	TypeRules DefaultTypeRules()
	{
		TypeRules r;
		// Order matters: the first rule that fits wins.
		TypeRule faith;  // Wintersun - Faiths of Skyrim: devotion, tenets, blessings of the faith
		faith.type = "Faith";
		faith.plugin = { "wintersun" };
		r.rules.push_back(faith);
		TypeRule blessing;  // shrine blessings
		blessing.type = "Blessing";
		blessing.nameStarts = { "blessing of", "blessing:" };
		r.rules.push_back(blessing);
		TypeRule stone;  // The Warrior Stone, ...
		stone.type = "Standing Stone";
		stone.nameContains = { "standing stone" };
		r.rules.push_back(stone);
		TypeRule stone2;
		stone2.type = "Standing Stone";
		stone2.nameRegex = "^the .+ stone$";
		r.rules.push_back(stone2);
		TypeRule curse;
		curse.type = "Curse";
		curse.nameContains = { "lycanthrop", "vampirism", "vampire lord", "beastblood", "werewolf" };
		r.rules.push_back(curse);
		TypeRule cc;
		cc.type = "Creation Club";
		cc.pluginRegex = "^cc[a-z]{2,10}sse[0-9]{3}";
		r.rules.push_back(cc);
		return r;
	}

	TypeRules ParseTypeRules(std::string_view a_json, std::string& a_error)
	{
		TypeRules out;
		const auto doc = nlohmann::json::parse(a_json, nullptr, false, true);  // comments allowed
		if (doc.is_discarded() || !doc.is_object()) {
			a_error = "not valid JSON (expected an object with a \"types\" list)";
			return out;
		}
		if (!doc.contains("types") || !doc["types"].is_array()) {
			a_error = "missing \"types\" list";
			return out;
		}
		for (const auto& e : doc["types"]) {
			if (!e.is_object()) {
				continue;
			}
			TypeRule r;
			r.type = Text(e, "type");
			r.plugin = Strings(e, "plugin");
			r.pluginRegex = Text(e, "pluginRegex");
			r.nameStarts = Strings(e, "nameStarts");
			r.nameContains = Strings(e, "nameContains");
			r.nameRegex = Text(e, "nameRegex");
			if (!r.type.empty()) {
				out.rules.push_back(std::move(r));
			}
		}
		return out;
	}

	TypeRules Combine(const TypeRules& a_first, const TypeRules& a_second)
	{
		TypeRules out = a_first;
		out.rules.insert(out.rules.end(), a_second.rules.begin(), a_second.rules.end());
		return out;
	}

	std::string ClassifyType(const Facts& a_facts, const TypeRules& a_rules)
	{
		const auto& s = a_facts.source;
		// Gear: a worn item carries the effect. A plain enchantment is an Enchantment; anything else on gear (set bonuses) is Gear.
		if (a_facts.worn.present) {
			return s.kind == SourceKind::Enchantment || s.kind == SourceKind::Unknown ? "Enchantment" : "Gear";
		}
		switch (s.kind) {
		case SourceKind::Enchantment:
			return "Enchantment";
		case SourceKind::Potion:
			return s.poison ? "Poison" : s.food ? "Food" : "Potion";
		case SourceKind::Ingredient:
			return "Ingredient";
		case SourceKind::Scroll:
			return "Scroll";
		case SourceKind::Disease:
			return "Disease";
		case SourceKind::Staff:
			return "Staff";
		case SourceKind::Unknown:
			return a_facts.caster.kind == CasterKind::Other ? "Other" : "Effect";
		default:
			break;
		}
		if (s.spellType == "voicePower") {
			return "Shout";
		}
		if (s.spellType == "power" || s.spellType == "lesserPower" || s.kind == SourceKind::Power || s.kind == SourceKind::LesserPower) {
			return "Power";
		}
		if (s.spellType == "addiction") {
			return "Addiction";
		}
		// Abilities and spells. Something somebody else cast on the player comes first, then the ways an ability reaches the player.
		if (a_facts.caster.kind == CasterKind::Other && s.kind == SourceKind::Spell) {
			return "Cast by other";
		}
		if (s.perk == "skill") {
			return "Skill Perk";
		}
		if (s.perk == "unique") {
			return "Unique Perk";
		}
		if (s.racial) {
			return "Racial";
		}
		for (const auto& r : a_rules.rules) {
			if (Matches(r, a_facts)) {
				return r.type;
			}
		}
		if (s.perkByName == "skill") {
			return "Skill Perk";
		}
		if (s.perkByName == "unique") {
			return "Unique Perk";
		}
		return s.kind == SourceKind::Spell ? "Spell" : "Ability";
	}
}
