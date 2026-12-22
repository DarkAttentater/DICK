#include "Effects.h"

#include <chrono>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace dick::fx::plugin
{
	namespace
	{
		FormKey KeyOf(const RE::TESForm* a_form)
		{
			if (!a_form) {
				return {};
			}
			const auto file = a_form->GetFile(0);  // the plugin that first defines the record
			if (!file) {
				return {};  // runtime-created form
			}
			const auto mask = file->IsLight() ? 0xFFFu : 0xFFFFFFu;
			return { ToLower(file->GetFilename()), a_form->GetFormID() & mask };
		}

		void Keywords(const RE::TESForm* a_form, std::vector<std::string>& a_out)
		{
			const auto kwForm = a_form ? a_form->As<RE::BGSKeywordForm>() : nullptr;
			if (!kwForm) {
				return;
			}
			kwForm->ForEachKeyword([&](RE::BGSKeyword* a_kw) {
				if (a_kw) {
					if (const char* edid = a_kw->GetFormEditorID(); edid && *edid) {
						a_out.emplace_back(edid);
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
		}

		const char* SpellTypeName(RE::MagicSystem::SpellType a_type)
		{
			using T = RE::MagicSystem::SpellType;
			switch (a_type) {
			case T::kSpell:
				return "spell";
			case T::kDisease:
				return "disease";
			case T::kPower:
				return "power";
			case T::kLesserPower:
				return "lesserPower";
			case T::kAbility:
				return "ability";
			case T::kPoison:
				return "poison";
			case T::kEnchantment:
				return "enchantment";
			case T::kPotion:
				return "potion";
			case T::kWortCraft:
				return "ingredient";
			case T::kLeveledSpell:
				return "leveledSpell";
			case T::kAddiction:
				return "addiction";
			case T::kVoicePower:
				return "voicePower";
			case T::kStaffEnchantment:
				return "staffEnchantment";
			case T::kScroll:
				return "scroll";
			default:
				return "unknown";
			}
		}

		SourceKind KindOf(const RE::MagicItem* a_item)
		{
			using T = RE::MagicSystem::SpellType;
			switch (a_item->GetFormType()) {
			case RE::FormType::Enchantment:
				return SourceKind::Enchantment;
			case RE::FormType::AlchemyItem:
				return SourceKind::Potion;
			case RE::FormType::Ingredient:
				return SourceKind::Ingredient;
			case RE::FormType::Scroll:
				return SourceKind::Scroll;
			case RE::FormType::Spell:
				break;
			default:
				return SourceKind::Unknown;
			}
			switch (a_item->GetSpellType()) {
			case T::kSpell:
			case T::kLeveledSpell:
				return SourceKind::Spell;
			case T::kDisease:
				return SourceKind::Disease;
			case T::kPower:
			case T::kVoicePower:
				return SourceKind::Power;
			case T::kLesserPower:
				return SourceKind::LesserPower;
			case T::kAbility:
				return SourceKind::Ability;
			case T::kEnchantment:
				return SourceKind::Enchantment;
			case T::kStaffEnchantment:
				return SourceKind::Staff;
			case T::kScroll:
				return SourceKind::Scroll;
			default:
				return SourceKind::Spell;
			}
		}

		// How abilities reach the player, for the Type column. Built from the player's current perks and race and kept for a few
		// seconds (the Magic menu asks for every row in quick succession).
		struct GrantIndex
		{
			std::unordered_set<const RE::TESForm*>       racial;
			std::unordered_map<const RE::TESForm*, bool> perkGranted;  // ability -> true when the perk sits in a skill tree
			std::unordered_map<std::string, bool>        perkByName;   // lower-case name of each perk the player has -> sits in a skill tree
			std::unordered_set<std::string>              racialNames;  // lower-case names of the race's abilities
			std::chrono::steady_clock::time_point        built{};
			bool                                         valid = false;
		};
		GrantIndex g_grants;
		std::mutex g_grantLock;

		void CollectTree(const RE::BGSSkillPerkTreeNode* a_node, std::unordered_set<const RE::BGSPerk*>& a_out, std::unordered_set<const RE::BGSSkillPerkTreeNode*>& a_seen, int a_depth)
		{
			if (!a_node || a_depth > 64 || !a_seen.insert(a_node).second) {
				return;
			}
			if (a_node->perk) {
				a_out.insert(a_node->perk);
			}
			for (const auto* child : a_node->children) {
				CollectTree(child, a_out, a_seen, a_depth + 1);
			}
		}

		const GrantIndex& Grants()
		{
			std::lock_guard l(g_grantLock);
			const auto      now = std::chrono::steady_clock::now();
			if (g_grants.valid && now - g_grants.built < std::chrono::seconds(3)) {
				return g_grants;
			}
			g_grants = GrantIndex{};
			g_grants.built = now;
			g_grants.valid = true;
			try {
				const auto player = RE::PlayerCharacter::GetSingleton();
				if (!player) {
					return g_grants;
				}
				auto addRacial = [](const RE::TESSpellList::SpellData* a_list) {
					if (!a_list || !a_list->spells) {
						return;
					}
					for (std::uint32_t i = 0; i < a_list->numSpells; ++i) {
						if (const auto spell = a_list->spells[i]) {
							g_grants.racial.insert(spell);
							if (const char* name = spell->GetName(); name && *name) {
								g_grants.racialNames.insert(ToLower(name));
							}
						}
					}
				};
				if (const auto data = RE::TESDataHandler::GetSingleton()) {  // a spell in any race's list is a racial ability
					for (const auto race : data->GetFormArray<RE::TESRace>()) {
						if (race) {
							addRacial(race->actorEffects);
						}
					}
				}
				if (const auto race = player->GetRace()) {
					addRacial(race->actorEffects);
					if (race->armorParentRace) {
						addRacial(race->armorParentRace->actorEffects);
					}
				}
				if (const auto base = player->GetActorBase()) {
					addRacial(base->GetSpellList());
				}
				std::unordered_set<const RE::BGSPerk*>              inTree;
				std::unordered_set<const RE::BGSSkillPerkTreeNode*> seen;
				for (int av = static_cast<int>(RE::ActorValue::kOneHanded); av <= static_cast<int>(RE::ActorValue::kEnchanting); ++av) {
					if (const auto info = RE::ActorValueList::GetActorValueInfo(static_cast<RE::ActorValue>(av))) {
						CollectTree(info->perkTree, inTree, seen, 0);
					}
				}
				if (const auto data = RE::TESDataHandler::GetSingleton()) {
					for (const auto perk : data->GetFormArray<RE::BGSPerk>()) {
						if (!perk || !player->HasPerk(perk)) {
							continue;
						}
						if (const char* perkName = perk->GetName(); perkName && *perkName) {
							auto [pit, fresh] = g_grants.perkByName.try_emplace(ToLower(perkName), false);
							pit->second = pit->second || inTree.contains(perk);
						}
						for (const auto entry : perk->perkEntries) {
							if (entry && entry->GetType() == RE::PERK_ENTRY_TYPE::kAbility) {
								if (const auto ability = static_cast<const RE::BGSAbilityPerkEntry*>(entry)->ability) {
									auto [it, fresh] = g_grants.perkGranted.try_emplace(ability, false);
									it->second = it->second || inTree.contains(perk);
								}
							}
						}
					}
				}
			} catch (...) {
			}
			return g_grants;
		}

		const char* ArchetypeName(std::uint32_t a_value)
		{
			static constexpr const char* kNames[] = {
				"ValueModifier", "Script", "Dispel", "CureDisease", "Absorb", "DualValueModifier", "Calm",
				"Demoralize", "Frenzy", "Disarm", "CommandSummoned", "Invisibility", "Light", "Darkness",
				"NightEye", "Lock", "Open", "BoundWeapon", "SummonCreature", "DetectLife", "Telekinesis",
				"Paralysis", "Reanimate", "SoulTrap", "TurnUndead", "Guide", "WerewolfFeed", "CureParalysis",
				"CureAddiction", "CurePoison", "Concussion", "ValueAndParts", "AccumulateMagnitude", "Stagger",
				"PeakValueModifier", "Cloak", "Werewolf", "SlowTime", "Rally", "EnhanceWeapon", "SpawnHazard",
				"Etherealize", "Banish", "SpawnScriptedRef", "Disguise", "GrabActor", "VampireLord"
			};
			return a_value < std::size(kNames) ? kNames[a_value] : "Unknown";
		}
	}

	bool BuildFacts(RE::ActiveEffect* a_effect, Facts& a_facts)
	{
		if (!a_effect) {
			return false;
		}
		try {
			a_facts = Facts{};

			const auto mgef = a_effect->effect ? a_effect->effect->baseEffect : a_effect->GetBaseObject();
			if (mgef) {
				auto& e = a_facts.effect;
				e.form = KeyOf(mgef);
				if (const char* edid = mgef->GetFormEditorID(); edid) {
					e.edid = edid;
				}
				Keywords(mgef, e.keywords);
				e.archetype = ArchetypeName(static_cast<std::uint32_t>(mgef->data.archetype));
				if (const auto avName = RE::ActorValueList::GetActorValueName(mgef->data.primaryAV)) {
					e.actorValue = avName;
				}
				e.detrimental = mgef->IsDetrimental();
			}

			if (const auto spell = a_effect->spell) {
				auto& s = a_facts.source;
				s.kind = KindOf(spell);
				s.form = KeyOf(spell);
				if (const char* edid = spell->GetFormEditorID(); edid) {
					s.edid = edid;
				}
				if (const char* name = spell->GetName(); name) {
					s.name = name;
				}
				Keywords(spell, s.keywords);
				s.plugin = s.form.plugin;
				if (const auto alch = spell->As<RE::AlchemyItem>()) {
					s.food = alch->IsFood();
					s.poison = alch->IsPoison();
				}
				if (spell->GetFormType() == RE::FormType::Spell) {
					s.spellType = SpellTypeName(spell->GetSpellType());
					const auto& g = Grants();
					s.racial = g.racial.contains(spell);
					if (const auto it = g.perkGranted.find(spell); it != g.perkGranted.end()) {
						s.perk = it->second ? "skill" : "unique";
					} else if (!s.name.empty()) {  // mods grant many perk abilities by script: the ability then carries the perk's name (weaker evidence than a perk entry)
								if (const auto byName = g.perkByName.find(ToLower(s.name)); byName != g.perkByName.end()) {
									s.perkByName = byName->second ? "skill" : "unique";
								}
							}
					if (!s.racial && !s.name.empty()) {  // sub-abilities of a racial ability share its name
						s.racial = g.racialNames.contains(ToLower(s.name));
					}
				}
			}

			// Caster
			if (const auto caster = a_effect->GetCasterActor(); caster) {
				auto& c = a_facts.caster;
				c.form = KeyOf(caster->GetBaseObject());
				if (caster->IsPlayerRef()) {
					c.kind = CasterKind::Player;
				} else if (caster->IsPlayerTeammate()) {
					c.kind = CasterKind::Follower;
				} else {
					c.kind = CasterKind::Other;
				}
			}

			// Hypothesis, unverified in game: for enchantments `source` is the worn item.
			if (const auto item = a_effect->source; item) {
				a_facts.worn.present = true;
				a_facts.worn.form = KeyOf(item);
				Keywords(item, a_facts.worn.keywords);
			}
			return true;
		} catch (...) {
			return false;
		}
	}
}

namespace dick::fx::plugin
{
	FormKey MakeFormKey(const RE::TESForm* a_form)
	{
		return KeyOf(a_form);
	}
}
