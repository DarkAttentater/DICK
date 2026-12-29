#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dick
{
	// 1.0.1: the icon rules of DICK.json that can be worked out from the game data alone, for the Recent Loot rules DICK writes.
	// An empty condition means "any"; a list means "any of".
	struct LootRule
	{
		std::vector<std::string> keywords;
		int                      part = 0;  // body slot (30-61) the piece must use; 0 = any
		std::vector<std::string> weights;   // "Light", "Heavy", "Clothing", "None", "Jewelry", "Other"
		std::string              label;     // iconLabel
		std::string              formType;  // "Armor", "Weapon", ...
		std::vector<std::string> formIds;   // normalised, see NormalFormId
		int                      mainPart = 0;  // the piece's lowest body slot
		std::vector<std::string> subTypes, bookTypes, actorValues, statuses;
	};

	struct LootItem
	{
		std::string   formType, formId, weight, subType, bookType, actorValue, status;
		std::uint32_t slotMask = 0;
	};

	// "Skyrim.esm|0x000D3EF" and "skyrim.ESM|d3ef" name the same form.
	inline std::string NormalFormId(std::string_view a_id)
	{
		const auto bar = a_id.find('|');
		if (bar == std::string_view::npos) {
			return {};
		}
		std::string out;
		for (const char c : a_id.substr(0, bar)) {
			out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		out += '|';
		auto hex = a_id.substr(bar + 1);
		if (hex.size() > 1 && hex[0] == '0' && (hex[1] == 'x' || hex[1] == 'X')) {
			hex.remove_prefix(2);
		}
		hex.remove_prefix(std::min(hex.find_first_not_of('0'), hex.size()));
		for (const char c : hex) {
			out += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
		}
		return out;
	}

	// As in Inventory Injector, every matching rule applies in order, so the last one with a label wins. "" = none.
	template <class HasKeyword>
	std::string LootLabelFor(const std::vector<LootRule>& a_rules, HasKeyword&& a_has, const LootItem& a_item)
	{
		const auto in = [](const std::vector<std::string>& a_allowed, const std::string& a_value) {
			return a_allowed.empty() || std::find(a_allowed.begin(), a_allowed.end(), a_value) != a_allowed.end();
		};
		const std::uint32_t mainBit = a_item.slotMask & (~a_item.slotMask + 1);
		for (auto rule = a_rules.rbegin(); rule != a_rules.rend(); ++rule) {
			if (!rule->formType.empty() && rule->formType != a_item.formType) {
				continue;
			}
			if (rule->part && !(a_item.slotMask & (1u << (rule->part - 30)))) {
				continue;
			}
			if (rule->mainPart && mainBit != (1u << (rule->mainPart - 30))) {
				continue;
			}
			if (!in(rule->formIds, a_item.formId) || !in(rule->weights, a_item.weight) || !in(rule->subTypes, a_item.subType) ||
				!in(rule->bookTypes, a_item.bookType) || !in(rule->actorValues, a_item.actorValue) || !in(rule->statuses, a_item.status)) {
				continue;
			}
			if (rule->keywords.empty() || std::any_of(rule->keywords.begin(), rule->keywords.end(), a_has)) {
				return rule->label;
			}
		}
		return {};
	}
}
