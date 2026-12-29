#include <bitset>
#include <map>
#include <set>
#include <variant>
#include <mutex>
#include "Effects.h"

#include <dick/ArmorName.h>
#include <dick/ArmorTypeKeywords.h>
#include <dick/BodyPiercing.h>
#include <dick/BookName.h>
#include <dick/Coins.h>
#include <dick/ListGate.h>
#include <dick/LootRules.h>
#include <dick/SortRender.h>
#include <dick/WheelFiles.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <nlohmann/json.hpp>
#include <thread>
#include <unordered_map>

namespace dick::fx::plugin
{
	namespace
	{
		constexpr const char* kListPath = "_root.Menu_mc.inventoryLists.itemList";
		constexpr double      kActiveEffectFormType = 18;  // Active Effects rows are magic-effect entries; spell rows are 22

		std::atomic_bool g_pending{ false };
		std::atomic_bool g_logRows{ false };  // one detailed per-row report after each menu open
		std::atomic<int> g_settle{ 0 };       // extra spaced-out passes still owed after the menu opened

		void Later(int a_frames, std::function<void()> a_fn)
		{
			if (const auto tasks = SKSE::GetTaskInterface()) {
				tasks->AddUITask([a_frames, a_fn]() {
					if (a_frames <= 0) {
						a_fn();
					} else {
						Later(a_frames - 1, a_fn);
					}
				});
			}
		}

		// 1.0.1: SKSE runs a UI task queued by a UI task in the same pass, so Later() counts passes, not frames. This one waits by the clock.
		void AfterMs(int a_ms, std::function<void()> a_fn)
		{
			std::thread([a_ms, fn = std::move(a_fn)]() {
				std::this_thread::sleep_for(std::chrono::milliseconds(a_ms));
				if (const auto tasks = SKSE::GetTaskInterface()) {
					tasks->AddUITask(fn);
				}
			}).detach();
		}

		// Item icon labels learned from the Inventory menu, keyed by "plugin|0xLOCALID" (stable across load orders).
		std::unordered_map<std::string, std::string> g_itemLabels;
		std::atomic_bool                              g_learnPending{ false };
		int                                           g_inventoryReports = 0;  // cap the diagnostic lines

		// 1.0.1: one gate per walk and menu; the walks run only when the gate sees a change.
		constexpr int                        kFollowUpMs = 250;  // labels and other mods' row data settle a little later
		dick::ListGate                       g_learnGate;
		std::map<std::string, dick::ListGate, std::less<>> g_totalsGates;
		std::atomic_int                      g_learnFollow{ 0 };  // only the follow-up of the latest change runs
		std::atomic_int                      g_totalsFollow{ 0 };
		bool                                  g_redraw = false;     // UI thread only: redraw the list even if no value changed
		int                                   g_written = 0;        // UI thread only: values written by the passes after items moved
		std::atomic<long long>                g_lastMoveMs{ 0 };
		std::atomic_bool                      g_moveWaiting{ false };

		// The cheap look at a list: a handful of Scaleform calls, whatever the number of rows.
		dick::ListState ReadListState(RE::GFxMovieView& a_movie, RE::GFxValue& a_list, RE::GFxValue& a_rows, const char* a_stamp)
		{
			dick::ListState state;
			state.rows = a_rows.GetArraySize();
			RE::GFxValue index;
			const char*  source = "not found";
			for (const char* path : { "_root.Menu_mc.inventoryLists.categoryList._selectedIndex", "_root.Menu_mc.inventoryLists._currCategoryIndex" }) {
				if (a_movie.GetVariable(&index, path) && index.IsNumber()) {
					state.category = static_cast<int>(index.GetNumber());
					source = path;
					break;
				}
			}
			if (static std::atomic_bool s_logged{ false }; !s_logged.exchange(true)) {
				SKSE::log::info("[effects] list gate: selected category read from {}", source);
			}
			auto marked = [&](std::uint32_t a_i) {
				RE::GFxValue row;
				return !a_rows.GetElement(a_i, &row) || !row.IsObject() || row.HasMember(a_stamp);
			};
			state.stamped = state.rows == 0 || (marked(0) && marked(state.rows - 1));
			if (RE::GFxValue selected; state.stamped && a_list.GetMember("_selectedIndex", &selected) && selected.IsNumber()) {
				const auto i = selected.GetNumber();
				if (i >= 0 && i < state.rows) {
					state.stamped = marked(static_cast<std::uint32_t>(i));
				}
			}
			return state;
		}

		// Logs slow full passes so the next lag report has numbers (at most 30 lines per session).
		struct PassTimer
		{
			const char*                           what;
			std::uint32_t                         rows;
			std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

			~PassTimer()
			{
				static std::atomic_int s_lines{ 0 };
				const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
				if (ms >= 5.0 && s_lines.fetch_add(1) < 30) {
					SKSE::log::info("[perf] {}: {} rows in {:.1f} ms", what, rows, ms);
				}
			}
		};

		std::filesystem::path LabelCachePath()
		{
			return "Data/SKSE/Plugins/DICK/cache/item-icon-labels.json";
		}

		void SaveLabelCache()
		{
			try {
				nlohmann::json doc;
				for (const auto& [k, v] : g_itemLabels) {
					doc["labels"][k] = v;
				}
				std::error_code ec;
				std::filesystem::create_directories(LabelCachePath().parent_path(), ec);
				std::ofstream(LabelCachePath()) << doc.dump(1);
			} catch (...) {
			}
		}

		// Reads the open Inventory menu's rows and remembers the icon label of every armor and weapon.
		int LearnLabels()
		{
			const auto ui = RE::UI::GetSingleton();
			if (!ui || !ui->IsMenuOpen(RE::InventoryMenu::MENU_NAME)) {
				return -1;
			}
			const auto menu = ui->GetMenu(RE::InventoryMenu::MENU_NAME);
			if (!menu || !menu->uiMovie) {
				return -1;
			}
			RE::GFxValue list, rows;
			if (!menu->uiMovie->GetVariable(&list, kListPath) || !list.GetMember("_entryList", &rows) || !rows.IsArray() || rows.GetArraySize() == 0) {
				return -1;
			}
			const auto pass = GetConfig().performanceMode ? g_learnGate.Check(ReadListState(*menu->uiMovie, list, rows, "dickLearned")) : dick::ListPass::kFresh;
			if (pass == dick::ListPass::kSkip) {
				return 0;
			}
			if (pass == dick::ListPass::kChanged) {
				AfterMs(kFollowUpMs, [mine = ++g_learnFollow] {
					if (mine == g_learnFollow) {
						g_learnGate.Reset();
						ScheduleLearnLabels(2);
					}
				});
			}
			const PassTimer timer{ "learn labels", rows.GetArraySize() };
			int learned = 0;
			int withLabel = 0;
			int armorRows = 0;
			for (std::uint32_t i = 0; i < rows.GetArraySize(); ++i) {
				RE::GFxValue row, typeVal, idVal, labelVal;
				if (!rows.GetElement(i, &row) || !row.IsObject()) {
					continue;
				}
				row.SetMember("dickLearned", RE::GFxValue(true));
				if (!row.GetMember("iconLabel", &labelVal) || !labelVal.IsString()) {
					continue;
				}
				++withLabel;
				if (!row.GetMember("formType", &typeVal) || !typeVal.IsNumber() || !row.GetMember("formId", &idVal) || !idVal.IsNumber()) {
					continue;
				}
				const auto type = static_cast<std::uint32_t>(typeVal.GetNumber());
				if (type != static_cast<std::uint32_t>(RE::FormType::Armor) && type != static_cast<std::uint32_t>(RE::FormType::Weapon) &&
					type != static_cast<std::uint32_t>(RE::FormType::AlchemyItem) && type != static_cast<std::uint32_t>(RE::FormType::Ingredient)) {
					continue;
				}
				++armorRows;
				const auto form = RE::TESForm::LookupByID(static_cast<std::uint32_t>(idVal.GetNumber()));
				const auto key = ToString(MakeFormKey(form));
				const std::string label = labelVal.GetString();
				if (!form || label.empty() || key == "<none>") {
					continue;
				}
				auto [it, inserted] = g_itemLabels.try_emplace(key, label);
				if (inserted || it->second != label) {
					it->second = label;
					++learned;
					SKSE::log::info("[effects] learned icon label: \"{}\" {} -> \"{}\"", form->GetName() ? form->GetName() : "", key, label);
				}
			}
			if (learned > 0 || g_inventoryReports < 6) {
				++g_inventoryReports;
				SKSE::log::info("[effects] inventory: {} rows, {} with an iconLabel, {} armor or weapon rows, {} labels learned", rows.GetArraySize(), withLabel, armorRows, learned);
			}
			if (learned > 0) {
				SaveLabelCache();
			}
			return learned;
		}

		// 1.0.0 tool (developer, off by default): while the flag file Data/SKSE/Plugins/DICK/dump_spell_icons.flag exists, the icon label SkyUI shows for every spell row of the
		// open Magic menu is written to Data/SKSE/Plugins/DICK/cache/spell-icon-labels.json (key "plugin|0xLOCALID"). tools/build_wheel_spells_100.py turns the official spells into
		// per-spell icons for the Wheeler / Orbit Menu wheels (KID cannot match effect data). Open every tab of the Magic menu once.
		std::map<std::string, std::tuple<std::string, std::string, std::string>> g_spellLabels;  // key -> {label, name, iconColor}
		std::atomic_bool                                           g_spellPending{ false };

		bool SpellDumpFlag()
		{
			std::error_code ec;
			return std::filesystem::exists("Data/SKSE/Plugins/DICK/dump_spell_icons.flag", ec);
		}

		int LearnSpellLabels()
		{
			const auto ui = RE::UI::GetSingleton();
			if (!ui || !ui->IsMenuOpen(RE::MagicMenu::MENU_NAME) || !SpellDumpFlag()) {
				return -1;
			}
			const auto menu = ui->GetMenu(RE::MagicMenu::MENU_NAME);
			RE::GFxValue list, rows;
			if (!menu || !menu->uiMovie || !menu->uiMovie->GetVariable(&list, kListPath) || !list.GetMember("_entryList", &rows) || !rows.IsArray() || rows.GetArraySize() == 0) {
				return -1;
			}
			int learned = 0;
			for (std::uint32_t i = 0; i < rows.GetArraySize(); ++i) {
				RE::GFxValue row, typeVal, idVal, labelVal, origId;
				if (!rows.GetElement(i, &row) || !row.IsObject() || !row.GetMember("formType", &typeVal) || !typeVal.IsNumber() || typeVal.GetNumber() == kActiveEffectFormType ||
					!row.GetMember("formId", &idVal) || !idVal.IsNumber() || !row.GetMember("iconLabel", &labelVal) || !labelVal.IsString() || row.GetMember("dickFormId", &origId)) {
					continue;
				}
				const auto form = RE::TESForm::LookupByID(static_cast<std::uint32_t>(idVal.GetNumber()));
				if (!form || !form->As<RE::SpellItem>()) {
					continue;
				}
				const auto key = ToString(MakeFormKey(form));
				const std::string label = labelVal.GetString();
				if (label.empty() || key == "<none>") {
					continue;
				}
				std::string color;
				if (RE::GFxValue colorVal; row.GetMember("iconColor", &colorVal)) {
					if (colorVal.IsNumber()) {
						color = std::format("#{:06X}", static_cast<std::uint32_t>(colorVal.GetNumber()) & 0xFFFFFF);
					} else if (colorVal.IsString() && colorVal.GetString()) {
						color = colorVal.GetString();
					}
				}
				auto [it, inserted] = g_spellLabels.try_emplace(key, std::make_tuple(label, std::string(form->GetName() ? form->GetName() : ""), color));
				if (inserted || std::get<0>(it->second) != label || std::get<2>(it->second) != color) {
					std::get<0>(it->second) = label;
					std::get<2>(it->second) = color;
					++learned;
				}
			}
			if (learned > 0) {
				try {
					nlohmann::json doc;
					for (const auto& [k, v] : g_spellLabels) {
						doc["spells"][k] = { { "label", std::get<0>(v) }, { "name", std::get<1>(v) }, { "color", std::get<2>(v) } };
					}
					std::error_code ec;
					std::filesystem::create_directories("Data/SKSE/Plugins/DICK/cache", ec);
					std::ofstream("Data/SKSE/Plugins/DICK/cache/spell-icon-labels.json") << doc.dump(1);
					SKSE::log::info("[effects] spell icon dump: {} spells recorded ({} new)", g_spellLabels.size(), learned);
				} catch (...) {
				}
			}
			return learned;
		}

		using EffectsByMgef = std::unordered_multimap<std::uint32_t, RE::ActiveEffect*>;

		// An Active Effects row identifies its effect by form id and its source only by the display
		// name in `cardName` (spell / enchantment name, or the worn item's name with a suffix such as
		// "(Legendary)"). Pair the row with an active effect whose names are consistent with that.
		RE::ActiveEffect* FindEffect(const EffectsByMgef& a_byMgef, std::uint32_t a_mgefId, const std::string& a_cardName)
		{
			const auto [first, last] = a_byMgef.equal_range(a_mgefId);
			if (first == last) {
				return nullptr;
			}
			if (std::distance(first, last) == 1) {
				return first->second;
			}
			auto consistent = [&](const char* a_name) {
				return a_name && *a_name && !a_cardName.empty() &&
				       (EqualsNoCase(a_name, a_cardName) || ContainsNoCase(a_cardName, a_name) || ContainsNoCase(a_name, a_cardName));
			};
			for (auto it = first; it != last; ++it) {
				const auto ae = it->second;
				if ((ae->spell && consistent(ae->spell->GetName())) || (ae->source && consistent(ae->source->GetName()))) {
					return ae;
				}
			}
			return nullptr;
		}

		// Extra columns of the Spells, Powers and Shouts tabs (Mod, Delivery, Cast, Casts, Effect, Cooldown). SkyUI does not carry this
		// data, so it is added to each row as dick* members the DICK column definitions read. Returns how many members changed.
		int ApplyMagicRows(RE::GFxMovieView& a_movie)
		{
			RE::GFxValue list, rows;
			if (!a_movie.GetVariable(&list, kListPath) || !list.GetMember("_entryList", &rows) || !rows.IsArray() || rows.GetArraySize() == 0) {
				return -1;
			}
			const auto player = RE::PlayerCharacter::GetSingleton();
			const double magicka = player ? player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kMagicka) : 0.0;
			int  changed = 0;
			auto setString = [&](RE::GFxValue& a_row, const char* a_member, const std::string& a_value) {
				RE::GFxValue cur;
				if (a_row.GetMember(a_member, &cur) && cur.IsString() && a_value == cur.GetString()) {
					return;
				}
				RE::GFxValue value;
				a_movie.CreateString(&value, a_value.c_str());
				if (a_row.SetMember(a_member, value)) {
					++changed;
				}
			};
			auto setNumber = [&](RE::GFxValue& a_row, const char* a_member, double a_value) {
				RE::GFxValue cur;
				if (a_row.GetMember(a_member, &cur) && cur.IsNumber() && cur.GetNumber() == a_value) {
					return;
				}
				if (a_row.SetMember(a_member, RE::GFxValue(a_value))) {
					++changed;
				}
			};
			auto modName = [](const RE::TESForm* a_form) {
				std::string name;
				if (const auto file = a_form ? a_form->GetFile(0) : nullptr) {
					name = file->GetFilename();
					if (const auto dot = name.rfind('.'); dot != std::string::npos && dot > 0) {
						name.resize(dot);
					}
				}
				return name;
			};
			// Text that is too long for its column would spill over the next one: cut it and end with "..".
			auto fit = [](std::string a_text, std::size_t a_max) {
				if (a_text.size() <= a_max) {
					return a_text;
				}
				std::size_t n = a_max > 2 ? a_max - 2 : a_max;
				while (n > 0 && (static_cast<unsigned char>(a_text[n]) & 0xC0) == 0x80) {
					--n;  // do not cut a multi-byte character
				}
				a_text.resize(n);
				return a_text + "..";
			};
			auto round1 = [](double a_v) {
				char buf[32];
				std::snprintf(buf, sizeof(buf), "%g", std::round(a_v * 10.0) / 10.0);
				return std::string(buf);
			};
			for (std::uint32_t i = 0; i < rows.GetArraySize(); ++i) {
				RE::GFxValue row, typeVal, idVal;
				if (!rows.GetElement(i, &row) || !row.IsObject() || !row.GetMember("formType", &typeVal) || !typeVal.IsNumber() ||
					!row.GetMember("formId", &idVal) || !idVal.IsNumber()) {
					continue;
				}
				const auto formType = static_cast<std::uint32_t>(typeVal.GetNumber());
				if (formType == static_cast<std::uint32_t>(kActiveEffectFormType)) {
					continue;
				}
				const auto form = RE::TESForm::LookupByID(static_cast<std::uint32_t>(idVal.GetNumber()));
				if (!form) {
					continue;
				}
				setString(row, "dickMod", fit(modName(form), 12));
				if (const auto shout = form->As<RE::TESShout>()) {
					std::string cooldown;
					for (const auto& v : shout->variations) {
						if (v.word) {
							cooldown += (cooldown.empty() ? "" : "/") + round1(v.recoveryTime);
						}
					}
					setString(row, "dickCooldown", cooldown.empty() ? "-" : cooldown + "s");
					continue;
				}
				const auto spell = form->As<RE::SpellItem>();
				if (!spell) {
					continue;
				}
				using D = RE::MagicSystem::Delivery;
				using C = RE::MagicSystem::CastingType;
				const char* delivery = "-";
				switch (spell->GetDelivery()) {
				case D::kSelf:
					delivery = "Self";
					break;
				case D::kTouch:
					delivery = "Touch";
					break;
				case D::kAimed:
					delivery = "Aimed";
					break;
				case D::kTargetActor:
					delivery = "Target";
					break;
				case D::kTargetLocation:
					delivery = "Location";
					break;
				default:
					break;
				}
				setString(row, "dickDelivery", delivery);
				const auto  cast = spell->GetCastingType();
				const char* castText = cast == C::kConcentration ? "Hold" : cast == C::kConstantEffect ? "Constant" : "Instant";
				setString(row, "dickCast", castText);
				double cost = 0.0;
				if (player) {
					cost = spell->CalculateMagickaCost(player);
				}
				if (cost > 0.0 && cast != C::kConstantEffect) {
					const double n = std::floor(magicka / cost);
					setNumber(row, "dickCastsNum", n);
					setString(row, "dickCasts", cast == C::kConcentration ? round1(magicka / cost) + "s" : std::to_string(static_cast<long long>(n)));
				} else {
					setNumber(row, "dickCastsNum", 0);
					setString(row, "dickCasts", "-");
				}
				std::string effect;
				if (const auto costliest = spell->GetCostliestEffectItem(); costliest && costliest->baseEffect && costliest->baseEffect->GetName()) {
					effect = costliest->baseEffect->GetName();
				}
				setString(row, "dickEffect", effect.empty() ? "-" : fit(effect, 12));
			}
			if (changed > 0) {
				RE::GFxValue lists;
				if (a_movie.GetVariable(&lists, "_root.Menu_mc.inventoryLists") && lists.HasMember("InvalidateListData")) {
					lists.Invoke("InvalidateListData");
				} else {
					list.Invoke("UpdateList");
				}
			}
			return changed;
		}

		// Returns how many fields changed, or -1 when the list is not ready / not showing Active Effects.
		std::string RaceLabelSuffix();

		int ApplyRows()
		{
			const auto ui = RE::UI::GetSingleton();
			if (!ui || !ui->IsMenuOpen(RE::MagicMenu::MENU_NAME)) {
				return -1;
			}
			const auto menu = ui->GetMenu(RE::MagicMenu::MENU_NAME);
			if (!menu || !menu->uiMovie) {
				return -1;
			}
			auto& movie = *menu->uiMovie;

			// Active Effects is the last category tab; other tabs share the same list data.
			{
				RE::GFxValue lists, cat, art;
				if (!movie.GetVariable(&lists, "_root.Menu_mc.inventoryLists") || !lists.GetMember("_currCategoryIndex", &cat) || !cat.IsNumber() ||
					!movie.GetVariable(&art, "_root.Menu_mc._categoryListIconArt") || !art.IsArray() || art.GetArraySize() == 0) {
					return -1;
				}
				if (static_cast<std::uint32_t>(cat.GetNumber()) != art.GetArraySize() - 1) {
					return ApplyMagicRows(movie);  // Spells, Powers, Shouts: the extra DICK columns
				}
			}

			RE::GFxValue list;
			if (!movie.GetVariable(&list, kListPath)) {
				return -1;
			}
			RE::GFxValue rows;
			if (!list.GetMember("_entryList", &rows) || !rows.IsArray()) {
				return -1;
			}
			const auto count = rows.GetArraySize();
			if (count == 0) {
				return -1;
			}

			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto target = player ? player->AsMagicTarget() : nullptr;
			const auto effects = target ? target->GetActiveEffectList() : nullptr;
			if (!effects) {
				return -1;
			}
			EffectsByMgef byMgef;
			for (auto* ae : *effects) {
				if (!ae) {
					continue;
				}
				if (const auto mgef = ae->effect ? ae->effect->baseEffect : ae->GetBaseObject()) {
					byMgef.emplace(mgef->GetFormID(), ae);
				}
			}

			const bool report = g_logRows.load();
			int        changed = 0;
			int        seen = 0;
			int        matched = 0;
			for (std::uint32_t i = 0; i < count; ++i) {
				RE::GFxValue row;
				if (!rows.GetElement(i, &row) || !row.IsObject()) {
					continue;
				}
				RE::GFxValue typeVal, idVal, cardVal, nameVal, origTypeVal;
				if (!row.GetMember("formType", &typeVal) || !typeVal.IsNumber() ||
					(row.GetMember("dickFormType", &origTypeVal) && origTypeVal.IsNumber() ? origTypeVal.GetNumber() : typeVal.GetNumber()) != kActiveEffectFormType ||
					!row.GetMember("formId", &idVal) || !idVal.IsNumber() ||
					!row.GetMember("effectName", &nameVal) || !nameVal.IsString()) {
					continue;
				}
				row.GetMember("cardName", &cardVal);
				const std::string cardName = cardVal.IsString() ? cardVal.GetString() : "";
				const std::string effectName = nameVal.GetString();
				// After iconFromWorn the row's formId is the item's; the effect id is kept in dickFormId.
				RE::GFxValue origVal;
				const bool   hasOrig = row.GetMember("dickFormId", &origVal) && origVal.IsNumber();
				const auto   mgefId = static_cast<std::uint32_t>(hasOrig ? origVal.GetNumber() : idVal.GetNumber());
				++seen;

				const auto ae = FindEffect(byMgef, mgefId, cardName);
				if (report) {
					SKSE::log::info("[effects]   row {} effect=\"{}\" cardName=\"{}\" formId={:08X} -> {}", i, effectName, cardName, mgefId,
						ae ? "paired with an active effect" : "no active effect paired");
				}
				if (!ae) {
					continue;
				}
				++matched;
				Facts facts;
				if (!BuildFacts(ae, facts)) {
					continue;
				}
				const auto assign = GetEngine().Resolve(facts);

				// Sets a string member only when it differs, so repeated passes are cheap and idempotent.
				auto setString = [&](const char* a_member, const std::string& a_value) {
					RE::GFxValue cur;
					if (row.GetMember(a_member, &cur) && cur.IsString() && a_value == cur.GetString()) {
						return;
					}
					RE::GFxValue value;
					movie.CreateString(&value, a_value.c_str());
					if (row.SetMember(a_member, value)) {
						++changed;
						if (GetConfig().logMatches) {
							const auto* rule = GetEngine().LastMatchedRule();
							SKSE::log::info("[effects] apply: row {} \"{}\" [{}] {} -> \"{}\" (rule {})", i, effectName, cardName, a_member, a_value, rule ? rule->id : "?");
						}
					}
				};
				// Type column: a rule's typeText wins, otherwise the type is worked out from the source (works in any load order).
				const std::string typeLabel = assign && assign->typeText ? *assign->typeText : ClassifyType(facts, *GetTypeRules());
				if (report) {
					SKSE::log::info("[effects]   row {} type=\"{}\" (source \"{}\" in {}, perk={}, racial={})", i, typeLabel, facts.source.name, facts.source.plugin, facts.source.perk.empty() ? "no" : facts.source.perk, facts.source.racial);
				}
				setString("effectType", typeLabel);
				if (!GetConfig().applyToMenu || !assign) {
					continue;  // source icons are off: only the Type column data is filled in
				}

				if (assign->iconLabel) {
					std::string label = *assign->iconLabel;
					if (label == "fx_racial") {
						label += RaceLabelSuffix();
					}
					setString("iconLabel", label);
				}
				if (assign->iconSource) {
					setString("iconSource", *assign->iconSource);
				}
				if (assign->sourceText) {  // Source column
					setString("cardName", *assign->sourceText);
				}
				// Icons come from PNGII, which picks them from the row's form id (and type / keywords). To get the
				// icon of another form, make the row impersonate that form. Originals are kept in dick* members (dickFormId, dickFormType).
				{
					const RE::TESForm* target = nullptr;
					const char*        via = "";
					if (assign->iconAsForm) {
						const auto dataHandler = RE::TESDataHandler::GetSingleton();
						const auto fid = dataHandler ? dataHandler->LookupFormID(assign->iconAsForm->id, assign->iconAsForm->plugin) : 0;
						target = fid ? RE::TESForm::LookupByID(fid) : nullptr;
						via = "iconAsForm";
					} else if (assign->iconFromWorn.value_or(false) && ae->source) {
						target = ae->source;
						via = "worn item";
					} else if (assign->iconFromSource.value_or(false) && ae->spell) {
						target = ae->spell;
						via = "source";
					}
					if (target) {
						const double targetId = target->GetFormID();
						const double targetType = static_cast<double>(std::to_underlying(target->GetFormType()));
						const bool   mimic = GetConfig().iconMimicType;
						RE::GFxValue curId, curType;
						row.GetMember("formId", &curId);
						row.GetMember("formType", &curType);
						const bool idDone = curId.IsNumber() && curId.GetNumber() == targetId;
						const bool typeDone = !mimic || (curType.IsNumber() && curType.GetNumber() == targetType);
						if (!(idDone && typeDone)) {
							RE::GFxValue probe;
							if (!row.GetMember("dickFormId", &probe)) {
								row.SetMember("dickFormId", idVal);
								row.SetMember("dickFormType", typeVal);
							}
							bool ok = row.SetMember("formId", RE::GFxValue(targetId));
							if (mimic) {
								ok = row.SetMember("formType", RE::GFxValue(targetType)) && ok;
								RE::GFxValue kws;
								movie.CreateObject(&kws);
								if (const auto kwForm = target->As<RE::BGSKeywordForm>()) {
									kwForm->ForEachKeyword([&](RE::BGSKeyword* a_kw) {
										if (a_kw && a_kw->GetFormEditorID() && *a_kw->GetFormEditorID()) {
											kws.SetMember(a_kw->GetFormEditorID(), RE::GFxValue(true));
										}
										return RE::BSContainer::ForEachResult::kContinue;
									});
								}
								row.SetMember("keywords", kws);
							}
							if (ok) {
								++changed;
								if (GetConfig().logMatches) {
									const auto* rule = GetEngine().LastMatchedRule();
									SKSE::log::info("[effects] apply: row {} \"{}\" [{}] now shows the icon of {} \"{}\" {:08X} (rule {})", i, effectName, cardName, via,
										target->GetName() ? target->GetName() : "", target->GetFormID(), rule ? rule->id : "?");
								}
							}
						}
						// The item's own label (learned from the Inventory menu) gives armor its generic icon; an explicit rule label wins.
						if (!assign->iconLabel) {
							if (const auto learnt = g_itemLabels.find(ToString(MakeFormKey(target))); learnt != g_itemLabels.end()) {
								setString("iconLabel", learnt->second);
							}
						}
					}
				}
				if (assign->iconLabelOnly.value_or(false) && assign->iconLabel) {
					RE::GFxValue curId;
					if (row.GetMember("formId", &curId) && curId.IsNumber() && curId.GetNumber() != 0.0) {
						RE::GFxValue probe;
						if (!row.GetMember("dickFormId", &probe)) {
							row.SetMember("dickFormId", idVal);
							row.SetMember("dickFormType", typeVal);
						}
						if (row.SetMember("formId", RE::GFxValue(0.0))) {
							++changed;
						}
					}
				}
				if (assign->nameText) {  // Name column
					setString("effectName", *assign->nameText);
					setString("text", *assign->nameText);
				}
			}

			if (report && seen > 0) {
				g_logRows = false;
				SKSE::log::info("[effects] apply: {} Active Effects rows, {} paired with an effect, {} fields changed", seen, matched, changed);
			}
			if (changed > 0) {
				// A tab switch makes SkyUI rebuild the list and PNGII redraw the icons; do the same refresh here.
				RE::GFxValue lists;
				if (movie.GetVariable(&lists, "_root.Menu_mc.inventoryLists") && lists.HasMember("InvalidateListData")) {
					lists.Invoke("InvalidateListData");
				} else {
					list.Invoke("UpdateList");
				}
			}
			return changed;
		}

		// Asks SkyUI to redraw the list from the rows it already holds (no data change).
		void RedrawActiveEffects()
		{
			const auto ui = RE::UI::GetSingleton();
			if (!ui || !ui->IsMenuOpen(RE::MagicMenu::MENU_NAME)) {
				return;
			}
			const auto menu = ui->GetMenu(RE::MagicMenu::MENU_NAME);
			if (!menu || !menu->uiMovie) {
				return;
			}
			RE::GFxValue list;
			if (menu->uiMovie->GetVariable(&list, kListPath) && list.HasMember("UpdateList")) {
				list.Invoke("UpdateList");
			}
		}

		// "_nord", "_dunmer" and so on for the player's race (empty for a race the icon pack has no emblem for): racial abilities show the race emblem.
		std::string RaceLabelSuffix()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto race = player ? player->GetRace() : nullptr;
			const char* edid = race ? race->GetFormEditorID() : nullptr;
			if (!edid) {
				return {};
			}
			static const std::pair<const char*, const char*> kRaces[] = { { "Nord", "nord" }, { "Imperial", "imperial" }, { "Breton", "breton" }, { "Redguard", "redguard" },
				{ "DarkElf", "dunmer" }, { "HighElf", "altmer" }, { "WoodElf", "bosmer" }, { "Orc", "orsimer" }, { "Khajiit", "khajiit" }, { "Argonian", "argonian" } };
			const std::string id = edid;
			for (const auto& [key, token] : kRaces) {
				if (id.rfind(key, 0) == 0) {
					return std::string("_") + token;
				}
			}
			return {};
		}

		std::atomic_bool g_totalsPending{ false };
		std::string      g_craftViewKey;  // unused since beta26
		// beta27: survival / Green Pact food fields come from other mods and only exist on the inventory-style rows. They are remembered per item here
		// (learned while the inventory, container, barter or gift menu is open) and copied onto the same items in the crafting menus.
		using FieldValue = std::variant<double, std::string>;
		std::unordered_map<std::uint32_t, std::map<std::string, FieldValue>> g_foodFields;
		const char* const kFoodFields[] = { "foodGreenPactDisplay", "foodGreenPact", "infoHunger", "SHHunger", "SHThirst", "restoreCold", "SHFW", "fWarmth" };

		// SkyUI has no total value / total weight fields. Total Value and Total Weight columns (and sorting by them)
		// read infoTotalValue / infoTotalWeight, so fill them in: value (or weight) times the stack count.
		// Returns -1 when the list is not built yet, otherwise how many rows were changed.
		// 0.12.0: the icon label of an enchantment (Enchanting Table, Enchantment tab). The rows have no form type PNGII can match, so DICK
		// works out a label from the enchantment's first effect and puts it on the row; the rules in 22_Dark-Enchant-Effects.json turn it into an icon.
		std::string EnchantLabel(const RE::EnchantmentItem* a_ench)
		{
			if (!a_ench || a_ench->effects.empty() || !a_ench->effects[0] || !a_ench->effects[0]->baseEffect) {
				return {};
			}
			const auto* mgef = a_ench->effects[0]->baseEffect;
			std::string edid = mgef->GetFormEditorID() ? mgef->GetFormEditorID() : "";
			for (auto& ch : edid) {
				ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
			}
			const auto has = [&](const char* w) { return edid.find(w) != std::string::npos; };
			using A = RE::EffectArchetypes::ArchetypeID;
			using V = RE::ActorValue;
			const auto arch = mgef->data.archetype;
			const auto av = mgef->data.primaryAV;
			if (arch == A::kAbsorb || has("absorb")) return "ench_absorb";
			if (arch == A::kParalysis || has("paraly")) return "ench_paralyze";
			if (arch == A::kSoulTrap || has("soultrap")) return "ench_soultrap";
			if (arch == A::kTurnUndead || arch == A::kBanish || has("banish") || has("turnundead")) return "ench_banish";
			if (arch == A::kDemoralize || arch == A::kCalm || arch == A::kFrenzy || has("fear")) return "ench_fear";
			if (arch == A::kInvisibility) return "ench_invisibility";
			if (has("waterbreath")) return "ench_waterbreathing";
			switch (av) {
			case V::kResistFire: return "ench_resist_fire";
			case V::kResistFrost: return "ench_resist_frost";
			case V::kResistShock: return "ench_resist_shock";
			case V::kResistMagic: return "ench_resist_magic";
			case V::kPoisonResist: return "ench_resist_poison";
			case V::kDamageResist: return "ench_armor";
			case V::kCarryWeight: return "ench_carryweight";
			case V::kWeaponSpeedMult: return "ench_speed";
			case V::kSpeedMult: return "ench_speed";
			case V::kBowSpeedBonus: return "ench_bowspeed";
			case V::kUnarmedDamage: return "ench_unarmed";
			case V::kHealRate: case V::kHealRateMult: return "ench_regen_health";
			case V::kMagickaRate: case V::kMagickaRateMult: return "ench_regen_magicka";
			case V::kStaminaRate: case V::kStaminaRateMult: return "ench_regen_stamina";
			case V::kOneHanded: return "ench_skill_onehanded";
			case V::kTwoHanded: return "ench_skill_twohanded";
			case V::kArchery: return "ench_skill_archery";
			case V::kBlock: return "ench_skill_blocking";
			case V::kSmithing: return "ench_skill_smithing";
			case V::kHeavyArmor: return "ench_skill_heavyarmor";
			case V::kLightArmor: return "ench_skill_lightarmor";
			case V::kPickpocket: return "ench_skill_pickpocket";
			case V::kLockpicking: return "ench_skill_lockpicking";
			case V::kSneak: return "ench_skill_sneak";
			case V::kAlchemy: return "ench_skill_alchemy";
			case V::kSpeech: return "ench_skill_speechcraft";
			case V::kAlteration: return "ench_skill_alteration";
			case V::kConjuration: return "ench_skill_conjuration";
			case V::kDestruction: return "ench_skill_destruction";
			case V::kIllusion: return "ench_skill_illusion";
			case V::kRestoration: return "ench_skill_restoration";
			case V::kEnchanting: return "ench_skill_enchanting";
			default: break;
			}
			const bool fortify = has("fortify") || arch == A::kPeakValueModifier;
			const char* stat = av == V::kHealth ? "health" : av == V::kMagicka ? "magicka" : av == V::kStamina ? "stamina" : nullptr;
			if (stat) {
				return std::string(fortify ? "ench_fortify_" : "ench_damage_") + stat;
			}
			if (has("fire")) return "ench_damage_fire";
			if (has("frost")) return "ench_damage_frost";
			if (has("shock")) return "ench_damage_shock";
			return "ench_other";
		}

		int ApplyTotals(std::string_view a_menuName)
		{
			const auto ui = RE::UI::GetSingleton();
			if (!ui || !ui->IsMenuOpen(a_menuName)) {
				if (a_menuName == RE::CraftingMenu::MENU_NAME) {
					g_craftViewKey.clear();
				}
				return -2;
			}
			const auto menu = ui->GetMenu(a_menuName);
			if (!menu || !menu->uiMovie) {
				return -2;
			}
			auto&         movie = *menu->uiMovie;
			RE::GFxValue list, rows;
			// The inventory-style menus keep their rows in inventoryLists.itemList. The crafting menus of SkyUI have their own list object; the
			// path is not known for sure, so several are tried (the first that has rows is used and logged).
			static const char* const kPaths[] = { kListPath, "_root.Menu.InventoryLists.itemList", "_root.Menu.InventoryLists.panelContainer.itemList", "_root.Menu_mc.CraftingLists.ItemsList", "_root.Menu_mc.CraftingLists.itemList", "_root.Menu_mc.CraftingLists.ItemList",
				"_root.Menu_mc.CraftingLists._itemList", "_root.Menu_mc.craftingLists.itemList", "_root.Menu_mc.craftingLists.ItemsList" };
			const char* usedPath = nullptr;
			for (const auto path : kPaths) {
				RE::GFxValue l, r;
				if (movie.GetVariable(&l, path) && l.GetMember("_entryList", &r) && r.IsArray() && r.GetArraySize() > 0) {
					list = l;
					rows = r;
					usedPath = path;
					break;
				}
			}
			if (!usedPath) {
				if (a_menuName == RE::CraftingMenu::MENU_NAME) {
					static std::atomic_int s_miss{ 0 };
					const int              n = s_miss.fetch_add(1);
					if (n == 40 || n == 400) {
						SKSE::log::info("[effects] crafting menu: no known list path has rows; logging the menu structure");
						DumpCraftingStructure();
					}
				}
				return -1;
			}
			if (a_menuName == RE::CraftingMenu::MENU_NAME) {
				// Beta20: log the first row of each kind of list (by form type and first name), and once the members of _root.Menu and of its item card.
				static std::mutex                  s_mx;
				static std::set<std::string>       s_seen;
				static bool                        s_menuDumped = false;
				RE::GFxValue first;
				if (rows.GetElement(0, &first) && first.IsObject()) {
					std::string keys, tag;
					first.VisitMembers([&](const char* a_key, const RE::GFxValue& a_member) {
						if (a_key) {
							keys += std::string(keys.empty() ? "" : ", ") + a_key + (a_member.IsNumber() ? "=" + std::to_string(a_member.GetNumber()) : a_member.IsString() ? std::string("=\"") + a_member.GetString() + "\"" : "");
							if (std::string_view(a_key) == "formType" && a_member.IsNumber()) {
								tag = std::to_string(static_cast<int>(a_member.GetNumber()));
							}
						}
					});
					std::lock_guard lk(s_mx);
					if (s_seen.size() < 12 && s_seen.insert(tag + "/" + std::to_string(rows.GetArraySize())).second) {
						SKSE::log::info("[effects] crafting menu list: {} ({} rows); first row: {}", usedPath, rows.GetArraySize(), keys);
						if (!s_menuDumped) {
							s_menuDumped = true;
							for (const char* p : { "_root.Menu", "_root.Menu.ItemInfo", "_root.Menu.ItemInfoHolder", "_root.Menu.ItemCard", "_root.Menu.ItemCard_mc", "_root.Menu.ItemInfo_mc" }) {
								RE::GFxValue node;
								if (movie.GetVariable(&node, p)) {
									std::string names;
									node.VisitMembers([&](const char* a_key, const RE::GFxValue& a_member) {
										if (a_key) {
											names += std::string(names.empty() ? "" : ", ") + a_key + (a_member.IsNumber() ? "=" + std::to_string(a_member.GetNumber()) : a_member.IsString() ? std::string("=\"") + a_member.GetString() + "\"" : "");
										}
									});
									SKSE::log::info("[effects] crafting menu node {}: {}", p, names);
								}
							}
						}
					}
				}
			}
			auto number = [](RE::GFxValue& a_row, const char* a_a, const char* a_b, double& a_out) {
				RE::GFxValue v;
				if (a_row.GetMember(a_a, &v) && v.IsNumber()) {
					a_out = v.GetNumber();
					return true;
				}
				if (a_b && a_row.GetMember(a_b, &v) && v.IsNumber()) {
					a_out = v.GetNumber();
					return true;
				}
				return false;
			};
			// 1.0.1: outside the crafting menus (whose rows follow the selection) the rows are only walked when something changed.
			if (a_menuName != RE::CraftingMenu::MENU_NAME && GetConfig().performanceMode) {
				auto gate = g_totalsGates.find(a_menuName);
				if (gate == g_totalsGates.end()) {
					gate = g_totalsGates.emplace(std::string(a_menuName), dick::ListGate{}).first;
				}
				const auto pass = gate->second.Check(ReadListState(movie, list, rows, "dickSeen"));
				if (pass == dick::ListPass::kSkip) {
					return 0;
				}
				if (pass == dick::ListPass::kChanged) {
					AfterMs(kFollowUpMs, [mine = ++g_totalsFollow] {
						if (mine == g_totalsFollow) {
							for (auto& [name, g] : g_totalsGates) {
								g.Reset();
							}
							ScheduleTotals(1);
						}
					});
				}
			}
			const PassTimer timer{ "row data", rows.GetArraySize() };
			int changed = 0;
			// Crafting menus (beta21/22): the Smelter and Tanning rack show the item that is broken down; the Grindstone and Workbench show the improved Damage
			// and Armor of the item the item card is showing (found by name, because SkyUI's selection index does not match the rows).
			const bool isCrafting = a_menuName == RE::CraftingMenu::MENU_NAME;
			const RE::BSTArray<RE::CraftingSubMenus::ConstructibleObjectMenu::ItemEntry>* recipes = nullptr;
			int                                                                           selIndex = -1, cardRow = -1;
			double                                                                        improvedDamage = -1, improvedArmor = -1, improvedValue = -1;
			if (isCrafting) {
				if (const auto cm = skyrim_cast<RE::CraftingMenu*>(menu.get())) {
					if (const auto com = skyrim_cast<RE::CraftingSubMenus::ConstructibleObjectMenu*>(cm->GetCraftingSubMenu())) {
						recipes = &com->recipes;
					}
				}
				RE::GFxValue idx;
				if (list.GetMember("_selectedIndex", &idx) && idx.IsNumber()) {
					selIndex = static_cast<int>(idx.GetNumber());
				}
				auto baseName = [](std::string a_n) {
					while (!a_n.empty() && a_n.back() == ' ') {
						a_n.pop_back();
					}
					const auto p = a_n.rfind(" (");
					if (p != std::string::npos && a_n.back() == ')') {
						a_n.erase(p);
					}
					return a_n;
				};
				RE::GFxValue upd, d;
				if (movie.GetVariable(&upd, "_root.Menu.ItemInfo.LastUpdateObj") && upd.IsObject()) {
					const bool hasDamage = upd.GetMember("damage", &d) && d.IsNumber();
					if (hasDamage) {
						improvedDamage = d.GetNumber();
					}
					const bool hasArmor = upd.GetMember("armor", &d) && d.IsNumber();
					if (hasArmor) {
						improvedArmor = d.GetNumber();
					}
					// 1.0.0: the item card also shows the improved value (tempering raises it); the list row shows it next to the improved damage and armor
					if ((hasDamage || hasArmor) && upd.GetMember("value", &d) && d.IsNumber()) {
						improvedValue = d.GetNumber();
					}
					RE::GFxValue nm;
					if ((hasDamage || hasArmor) && upd.GetMember("name", &nm) && nm.IsString()) {
						const std::string want = baseName(nm.GetString());
						int               firstMatch = -1;
						for (std::uint32_t i = 0; i < rows.GetArraySize(); ++i) {
							RE::GFxValue r, t, fi;
							if (!rows.GetElement(i, &r) || !r.IsObject() || !r.GetMember("text", &t) || !t.IsString() || baseName(t.GetString()) != want) {
								continue;
							}
							if (firstMatch < 0) {
								firstMatch = static_cast<int>(i);
							}
							if (r.GetMember("filteredIndex", &fi) && fi.IsNumber() && static_cast<int>(fi.GetNumber()) == selIndex) {
								cardRow = static_cast<int>(i);
								break;
							}
						}
						if (cardRow < 0) {
							cardRow = firstMatch;
						}
						static std::atomic_int s_cardLog{ 0 };
						static std::string     s_lastCard;
						std::string            names = std::string(nm.GetString()) + " -> row " + std::to_string(cardRow) + " damage=" + std::to_string(improvedDamage) + " armor=" + std::to_string(improvedArmor) + " value=" + std::to_string(improvedValue);
						if (names != s_lastCard && s_cardLog.fetch_add(1) < 20) {
							s_lastCard = names;
							SKSE::log::info("[effects] crafting card: {} (selected index {})", names, selIndex);
						}
					}
				}
			}
			// beta24: log the category (tab) entries of every kind of crafting list once: their flag numbers tell which view SkyUI picks.
			if (isCrafting) {
				static std::set<std::string> s_catSeen;
				RE::GFxValue                 cats, el;
				for (const char* path : { "_root.Menu.InventoryLists.CategoriesList", "_root.Menu.InventoryLists.categoriesList" }) {
					if (movie.GetVariable(&cats, path) && cats.GetMember("_entryList", &el) && el.IsArray()) {
						std::string line;
						for (std::uint32_t k = 0; k < el.GetArraySize(); ++k) {
							RE::GFxValue e, t, f;
							if (el.GetElement(k, &e) && e.IsObject()) {
								std::string txt = e.GetMember("text", &t) && t.IsString() ? t.GetString() : "?";
								const double fl = e.GetMember("flag", &f) && f.IsNumber() ? f.GetNumber() : -1;
								line += (line.empty() ? "" : "; ") + txt + "=" + std::to_string(static_cast<long long>(fl));
							}
						}
						const std::string key = std::string(recipes ? "construct" : "improve") + "|" + line;
						if (s_catSeen.size() < 8 && s_catSeen.insert(key).second) {
							SKSE::log::info("[effects] crafting categories ({}, {} rows): {}", recipes ? "construct" : "improve", rows.GetArraySize(), line);
						}
						break;
					}
				}
			}
			// beta23: SkyUI picks the column view of a crafting list from the tab flag. The Grindstone and the Workbench both get the weapon view, and the
			// Forge shares its default view with the Smelter and the Tanning rack, so the plugin asks the layout for the right view: weapon or armor columns
			// for the improve lists, and the "FROM" view for the Smelter and the Tanning rack.
			bool viewPending = false;
			std::string subtype;
			if (isCrafting && rows.GetArraySize() > 0) {
				RE::GFxValue st;
				if (movie.GetVariable(&st, "_root.Menu.InventoryLists._subtypeName") && st.IsString()) {
					subtype = st.GetString();
				}
				// The tab (category) flag of the open list.
				double tabFlag = -1;
				{
					RE::GFxValue cats, idx, entries, e, f;
					for (const char* path : { "_root.Menu.InventoryLists.CategoriesList", "_root.Menu.InventoryLists.categoriesList" }) {
						if (movie.GetVariable(&cats, path) && cats.GetMember("_selectedIndex", &idx) && idx.IsNumber() && cats.GetMember("_entryList", &entries) && entries.IsArray() &&
							entries.GetElement(static_cast<std::uint32_t>(std::max(0.0, idx.GetNumber())), &e) && e.IsObject() && e.GetMember("flag", &f) && f.IsNumber()) {
							tabFlag = f.GetNumber();
							break;
						}
					}
				}
				RE::GFxValue r0, ft;
				const double row0Type = rows.GetElement(0, &r0) && r0.IsObject() && r0.GetMember("formType", &ft) && ft.IsNumber() ? ft.GetNumber() : -1;
				const auto   cm = skyrim_cast<RE::CraftingMenu*>(menu.get());
				const auto   sub = cm ? cm->GetCraftingSubMenu() : nullptr;
				// SkyUI's flag numbers (read from its Flash code): craft weapons 1, craft armor 4; the flags below belong to views of DICK's own (add_columns_0111.py)
				double      wantFlag = -1;
				const char* wantName = nullptr;
				if (subtype.find("Enchant") != std::string::npos) {
					if (tabFlag == 5) {
						wantFlag = 4096;  // enchanting table, Item tab: damage and armor columns
						wantName = "enchant items";
					} else if (tabFlag == 64) {
						wantFlag = 65536;  // enchanting table, Soul Gem tab: soul size column
						wantName = "enchant soul gems";
					}
				} else if (subtype == "Smithing" || (subtype.empty() && !recipes)) {
					if (row0Type == 26) {
						wantFlag = 4;
						wantName = "armor";
					} else if (row0Type == 41) {
						wantFlag = 1;
						wantName = "weapons";
					}
				} else if (recipes) {
					if (sub && sub->furniture && (sub->furniture->HasKeywordString("CraftingSmelter") || sub->furniture->HasKeywordString("CraftingTanningRack"))) {
						wantFlag = 1073741824;
						wantName = "from";
					} else if (row0Type == 46 && tabFlag != 4 && tabFlag != 8) {
						wantFlag = 131072;  // cooking pot and oven: food columns
						wantName = "food";
					}
				}
				RE::GFxValue layout;
				if (list.GetMember("layout", &layout) && layout.IsObject()) {
					RE::GFxValue lf, av, vl;
					const double current = layout.GetMember("_lastFilterFlag", &lf) && lf.IsNumber() ? lf.GetNumber() : -2.0;
					static std::set<std::string> s_diag;
					{
						const double active = layout.GetMember("_activeViewIndex", &av) && av.IsNumber() ? av.GetNumber() : -1.0;
						const double views = layout.GetMember("_viewList", &vl) && vl.IsArray() ? static_cast<double>(vl.GetArraySize()) : -1.0;
						const std::string key = subtype + "|" + std::to_string(static_cast<long long>(tabFlag)) + "|" + std::to_string(static_cast<long long>(current)) + "|" + std::to_string(static_cast<long long>(active));
						if (s_diag.size() < 40 && s_diag.insert(key).second) {
							SKSE::log::info("[effects] crafting layout: subtype \"{}\" tab flag {} layout flag {} active view {} of {} (row0 type {}) wants {}", subtype, tabFlag, current, active, views, row0Type, wantName ? wantName : "default");
						}
					}
					if (wantName && current != wantFlag) {  // SkyUI resets the view whenever it handles a tab change or refreshes the list: switch again whenever it differs
						RE::GFxValue flag(wantFlag), res;
						const bool   ok = layout.Invoke("changeFilterFlag", &res, &flag, 1);
						static std::atomic_int s_viewLog{ 0 };
						if (s_viewLog.fetch_add(1) < 80) {
							SKSE::log::info("[effects] crafting view {}: layout was on flag {}, {}", wantName, current, ok ? "switched" : "switch call failed");
						}
						if (ok) {
							list.Invoke("UpdateList");
						}
					}
				} else {
					viewPending = true;  // the layout is not built yet: look again shortly
				}
			}
			RE::CraftingSubMenus::EnchantConstructMenu* enchSub = nullptr;
			if (isCrafting) {
				const auto cmenu = skyrim_cast<RE::CraftingMenu*>(menu.get());
				enchSub = cmenu ? skyrim_cast<RE::CraftingSubMenus::EnchantConstructMenu*>(cmenu->GetCraftingSubMenu()) : nullptr;
			}
			for (std::uint32_t i = 0; i < rows.GetArraySize(); ++i) {
				RE::GFxValue row;
				if (!rows.GetElement(i, &row) || !row.IsObject()) {
					continue;
				}
				if (!isCrafting) {
					row.SetMember("dickSeen", RE::GFxValue(true));
				}
				if (enchSub && GetConfig().enchantIcons) {
					// Enchantment tab: the row is one of the table's enchantment entries; its index and name must agree before a label is set.
					double ix = -1;
					RE::GFxValue tx;
					if (number(row, "itemIndex", nullptr, ix) && ix >= 0 && ix < enchSub->listEntries.size() && row.GetMember("text", &tx) && tx.IsString()) {
						const auto& entry = enchSub->listEntries[static_cast<std::uint32_t>(ix)];
						const auto  flags = entry ? static_cast<std::uint32_t>(entry->filterFlag.underlying()) : 0u;
						if (entry && (flags & 0x30) && !(flags & 0xF)) {  // EffectWeapon / EffectArmor only
							const auto* ee = static_cast<RE::CraftingSubMenus::EnchantConstructMenu::EnchantmentEntry*>(entry.get());
							const auto  label = EnchantLabel(ee->data);
							static std::atomic_int s_enchLog{ 0 };
							if (s_enchLog.fetch_add(1) < 12) {
								SKSE::log::info("[effects] enchantment row {} \"{}\": label \"{}\"", i, tx.GetString(), label);
							}
							if (!label.empty() && label != "ench_other") {
								RE::GFxValue old;
								if (!row.GetMember("iconLabel", &old) || !old.IsString() || label != old.GetString()) {
									RE::GFxValue sv;
									movie.CreateString(&sv, label.c_str());
									row.SetMember("iconLabel", sv);
									++changed;
								}
							}
						}
					}
				}
				double count = 1, value = 0, weight = 0;
				number(row, "count", nullptr, count);
				if (count < 1) {
					count = 1;
				}
				const bool hasValue = number(row, "infoValue", "value", value);
				const bool hasWeight = number(row, "infoWeight", "weight", weight);
				if (hasValue) {
					const double total = std::round(value * count);
					RE::GFxValue old;
					if (!row.GetMember("infoTotalValue", &old) || !old.IsNumber() || old.GetNumber() != total) {
						row.SetMember("infoTotalValue", RE::GFxValue(total));
						++changed;
					}
				}
				// Weapon / armor facts for the extra columns (Base Damage, Speed, Reach, Stagger, Base Armor, Slot).
				{
					RE::GFxValue idVal, typeVal;
					if (row.GetMember("formId", &idVal) && idVal.IsNumber()) {
						const auto form = RE::TESForm::LookupByID(static_cast<std::uint32_t>(idVal.GetNumber()));
						auto setNum = [&](const char* a_name, double a_v) {
							RE::GFxValue old;
							if (!row.GetMember(a_name, &old) || !old.IsNumber() || old.GetNumber() != a_v) {
								row.SetMember(a_name, RE::GFxValue(a_v));
								++changed;
							}
						};
						auto round2 = [](double a_v) { return std::round(a_v * 100.0) / 100.0; };
						if (const auto weap = form ? form->As<RE::TESObjectWEAP>() : nullptr) {
							setNum("infoBaseDamage", weap->GetAttackDamage());
							setNum("infoSpeed", round2(weap->weaponData.speed));
							setNum("infoReach", round2(weap->weaponData.reach));
							setNum("infoStagger", round2(weap->weaponData.staggerValue));
						} else if (const auto ammo = form ? form->As<RE::TESAmmo>() : nullptr) {
							setNum("infoBaseDamage", ammo->data.damage);
						} else if (const auto armo = form ? form->As<RE::TESObjectARMO>() : nullptr) {
							setNum("infoBaseArmor", std::round(armo->armorRating / 100.0));
							// Survival Mode warmth (UESP Skyrim:Cold): head, body, hands and feet pieces give 8/18/29, 17/27/54 or 7/13/24 points for a cold,
							// normal or warm item. The tier comes from the Survival_ArmorCold / Survival_ArmorWarm keywords (none = normal).
							{
								const auto mask = static_cast<std::uint32_t>(armo->GetSlotMask().underlying());
								const int  tier = armo->HasKeywordString("Survival_ArmorWarm") ? 2 : armo->HasKeywordString("Survival_ArmorCold") ? 0 : 1;
								static const int kHead[3] = { 8, 18, 29 }, kBody[3] = { 17, 27, 54 }, kHand[3] = { 7, 13, 24 };
								int        warmth = 0;
								const bool bodyAndHead = armo->HasKeywordString("Survival_BodyAndHead");
								// An item counts once, by its main slot (body, then head, then hands, then feet); the keyword Survival_BodyAndHead (hooded robes)
								// gives it the body and the head value. Circlets (slot 42 alone), jewelry and shields have no warmth.
								if (bodyAndHead) {
									warmth = kBody[tier] + kHead[tier];
								} else if (mask & (1u << 2)) {
									warmth = kBody[tier];  // slot 32
								} else if (mask & ((1u << 0) | (1u << 1))) {
									warmth = kHead[tier];  // slots 30 and 31
								} else if (mask & (1u << 3)) {
									warmth = kHand[tier];  // slot 33
								} else if (mask & (1u << 7)) {
									warmth = kHand[tier];  // slot 37 (feet)
								}
								setNum("infoWarmth", static_cast<double>(warmth));
								
							}
							RE::GFxValue old;
							if (!row.GetMember("bipedSlotsDisplay", &old) || !old.IsString()) {
								std::string slots;
								const auto  mask = static_cast<std::uint32_t>(armo->GetSlotMask().underlying());
								for (int b = 0; b < 32; ++b) {
									if (mask & (1u << b)) {
										slots += (slots.empty() ? "" : ",") + std::to_string(b + 30);
									}
								}
								RE::GFxValue s;
								movie.CreateString(&s, slots.empty() ? "-" : slots.c_str());
								row.SetMember("bipedSlotsDisplay", s);
								++changed;
							}
						}
					}
				}
				if (!isCrafting) {
					RE::GFxValue fidv;
					if (row.GetMember("formId", &fidv) && fidv.IsNumber()) {
						std::map<std::string, FieldValue> got;
						for (const char* name : kFoodFields) {
							RE::GFxValue v;
							if (row.GetMember(name, &v)) {
								if (v.IsNumber()) {
									got[name] = v.GetNumber();
								} else if (v.IsString() && v.GetString()) {
									got[name] = std::string(v.GetString());
								} else if (v.IsBool()) {
									got[name] = v.GetBool() ? 1.0 : 0.0;
								}
							}
						}
						if (!got.empty()) {
							g_foodFields[static_cast<std::uint32_t>(fidv.GetNumber())] = std::move(got);
						}
					}
				}
				if (isCrafting) {
					auto setNum = [&](const char* a_name, double a_v) {
						RE::GFxValue old;
						if (!row.GetMember(a_name, &old) || !old.IsNumber() || old.GetNumber() != a_v) {
							row.SetMember(a_name, RE::GFxValue(a_v));
							++changed;
						}
					};
					double     cur = 0;
					const bool isCardRow = static_cast<int>(i) == cardRow;
					if (number(row, "damage", nullptr, cur)) {
						setNum("infoDamage", std::round(isCardRow && improvedDamage >= 0 ? improvedDamage : cur));
					}
					if (number(row, "armor", nullptr, cur)) {
						setNum("infoArmor", std::round(isCardRow && improvedArmor >= 0 ? improvedArmor : cur));
					}
					{
						// Grindstone and Workbench: the selected item shows its improved value and value per weight; the row remembers SkyUI's own value
						// ("dickBaseValue") so that it goes back when the selection moves on
						double       w = 0;
						RE::GFxValue baseV;
						if (isCardRow && improvedValue >= 0 && (improvedDamage >= 0 || improvedArmor >= 0)) {
							if (!row.GetMember("dickBaseValue", &baseV) && row.GetMember("infoValue", &baseV) && baseV.IsNumber()) {
								row.SetMember("dickBaseValue", baseV);
							}
							setNum("infoValue", std::round(improvedValue));
							if (number(row, "weight", nullptr, w)) {
								setNum("infoValueWeight", w > 0 ? std::round(improvedValue / w * 100.0) / 100.0 : 0.0);
							}
						} else if (row.GetMember("dickBaseValue", &baseV) && baseV.IsNumber()) {
							setNum("infoValue", baseV.GetNumber());
							if (number(row, "weight", nullptr, w)) {
								setNum("infoValueWeight", w > 0 ? std::round(baseV.GetNumber() / w * 100.0) / 100.0 : 0.0);
							}
						}
					}
					auto setStr = [&](const char* a_name, const std::string& a_v) {
						RE::GFxValue old;
						if (!row.GetMember(a_name, &old) || !old.IsString() || a_v != old.GetString()) {
							RE::GFxValue sv;
							movie.CreateString(&sv, a_v.c_str());
							row.SetMember(a_name, sv);
							++changed;
						}
					};
					{
						double       v = 0, w = 0;
						RE::GFxValue old;
						if (!(row.GetMember("infoValue", &old) && old.IsNumber()) && number(row, "value", nullptr, v)) {
							setNum("infoValue", v);  // the Alchemy list has no infoValue: its Value column read nothing
						}
						if (!(row.GetMember("infoWeight", &old) && old.IsNumber()) && number(row, "weight", nullptr, w)) {
							setNum("infoWeight", w);
						}
						if (!(row.GetMember("infoValueWeight", &old) && old.IsNumber()) && number(row, "value", nullptr, v) && number(row, "weight", nullptr, w)) {
							setNum("infoValueWeight", w > 0 ? std::round(v / w * 100.0) / 100.0 : 0.0);
						}
					}
					RE::GFxValue fidv;
					if (row.GetMember("formId", &fidv) && fidv.IsNumber()) {
						const auto fid = static_cast<std::uint32_t>(fidv.GetNumber());
						const auto frm = RE::TESForm::LookupByID(fid);
						if (const auto ing = frm ? frm->As<RE::IngredientItem>() : nullptr) {
							const int known = static_cast<int>(std::bitset<4>(ing->gamedata.knownEffectFlags & 0xF).count());
							setNum("dickKnownNum", known);
							setStr("dickKnown", known == 0 ? std::string("None") : known >= 4 ? std::string("All") : std::to_string(known) + "/4");
						} else if (const auto gem = frm ? frm->As<RE::TESSoulGem>() : nullptr) {
							static const char* const kSoul[] = { "Empty", "Petty", "Lesser", "Common", "Greater", "Grand", "Black" };
							const int level = std::clamp(static_cast<int>(gem->GetContainedSoul()), 0, 6);
							setNum("soulSize", level);
							{
								RE::GFxValue gs;
								if (!(row.GetMember("gemSize", &gs) && gs.IsNumber())) {
									setNum("gemSize", std::clamp(static_cast<int>(gem->GetMaximumCapacity()), 0, 5));  // 1 petty .. 5 grand, as SkyUI numbers it
								}
							}
							setStr("soulSizeDisplay", kSoul[level]);
						}
						if (const auto it = g_foodFields.find(fid); it != g_foodFields.end()) {
							for (const auto& [name, val] : it->second) {
								RE::GFxValue old;
								if (const auto* d = std::get_if<double>(&val)) {
									if (!row.GetMember(name.c_str(), &old) || !old.IsNumber() || old.GetNumber() != *d) {
										row.SetMember(name.c_str(), RE::GFxValue(*d));
										++changed;
									}
								} else {
									setStr(name.c_str(), std::get<std::string>(val));
								}
							}
						}
					}
					double itemIndex = -1;
					if (recipes && number(row, "itemIndex", nullptr, itemIndex) && itemIndex >= 0 && itemIndex < recipes->size()) {
						const auto obj = (*recipes)[static_cast<std::uint32_t>(itemIndex)].constructibleObject;
						if (obj) {
							std::string text;
							obj->requiredItems.ForEachContainerObject([&](RE::ContainerObject& a_o) {
								if (a_o.obj) {
									const char* n = a_o.obj->GetName();
									text += (text.empty() ? "" : ", ") + std::string(n && *n ? n : "?") + (a_o.count > 1 ? " (" + std::to_string(a_o.count) + ")" : "");
								}
								return RE::BSContainer::ForEachResult::kContinue;
							});
							RE::GFxValue old;
							if (!text.empty() && (!row.GetMember("infoIngredient", &old) || !old.IsString() || text != old.GetString())) {
								RE::GFxValue sv;
								movie.CreateString(&sv, text.c_str());
								row.SetMember("infoIngredient", sv);
								++changed;
							}
						}
					}
				}
				if (hasWeight) {
					const double total = std::round(weight * count * 100.0) / 100.0;
					RE::GFxValue old;
					if (!row.GetMember("infoTotalWeight", &old) || !old.IsNumber() || old.GetNumber() != total) {
						row.SetMember("infoTotalWeight", RE::GFxValue(total));
						++changed;
					}
				}
			}
			g_written += changed;
			if (changed > 0 || (g_redraw && !isCrafting)) {
				RE::GFxValue lists;
				if (movie.GetVariable(&lists, "_root.Menu_mc.inventoryLists") && lists.HasMember("InvalidateListData")) {
					lists.Invoke("InvalidateListData");
				} else {
					list.Invoke("UpdateList");
				}
				if (!isCrafting) {
					list.Invoke("UpdateList");  // InvalidateListData alone leaves a changed row undrawn until the selection moves (1.0.0 bug)
				}
			}
			if (viewPending && changed == 0) {
				return -1;
			}
			return changed;
		}
	}

	void RequestRowReport()
	{
		g_settle = 3;
		g_logRows = true;
	}

	void ScheduleApply(int a_retries)
	{
		if (g_pending.exchange(true)) {
			return;  // one queued task is enough
		}
		const auto tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			g_pending = false;
			return;
		}
		tasks->AddUITask([a_retries]() {
			g_pending = false;
			try {
				const auto result = ApplyRows();
				// PNGII and SkyUI keep rebuilding rows after the menu opens, so repeat a few times, spaced out, until it settles.
				if (result > 0 && g_settle > 0) {
					--g_settle;
					Later(20, [] { ScheduleApply(2); });
				} else if (result > 0) {
					Later(40, [] { RedrawActiveEffects(); });  // the icon mod draws rows lazily: ask for one more redraw once the rows are final
				}
				// List not built yet (menu just opened): look again next frame.
				if (result < 0 && a_retries > 0) {
					ScheduleApply(a_retries - 1);
				}
			} catch (const std::exception& e) {
				SKSE::log::error("[effects] apply failed: {}", e.what());
			} catch (...) {
				SKSE::log::error("[effects] apply failed");
			}
		});
	}
}

namespace dick::fx::plugin
{
	// beta24: once per session, logs the category (tab) flags of the Magic menu, to learn SkyUI's flag numbers.
	void LogMagicCategories()
	{
		static std::atomic_bool s_done{ false };
		if (s_done.exchange(true)) {
			return;
		}
		Later(60, [] {
			try {
				const auto ui = RE::UI::GetSingleton();
				const auto menu = ui ? ui->GetMenu(RE::MagicMenu::MENU_NAME) : nullptr;
				if (!menu || !menu->uiMovie) {
					return;
				}
				RE::GFxValue cats, el;
				for (const char* path : { "_root.Menu_mc.inventoryLists.categoriesList", "_root.Menu_mc.inventoryLists.CategoriesList", "_root.Menu_mc.inventoryLists.panelContainer.categoriesList" }) {
					if (menu->uiMovie->GetVariable(&cats, path) && cats.GetMember("_entryList", &el) && el.IsArray()) {
						std::string line;
						for (std::uint32_t k = 0; k < el.GetArraySize(); ++k) {
							RE::GFxValue e, t, f;
							if (el.GetElement(k, &e) && e.IsObject()) {
								std::string txt = e.GetMember("text", &t) && t.IsString() ? t.GetString() : "?";
								const double fl = e.GetMember("flag", &f) && f.IsNumber() ? f.GetNumber() : -1;
								line += (line.empty() ? "" : "; ") + txt + "=" + std::to_string(static_cast<long long>(fl));
							}
						}
						SKSE::log::info("[effects] magic categories: {}", line);
						return;
					}
				}
				SKSE::log::info("[effects] magic categories: list not found");
			} catch (...) {
			}
		});
	}

	void RequestListRefresh()
	{
		// Both settings: the list fills after the menu opens, with no input to trigger a read.
		Later(0, [] {
			g_learnGate.Reset();
			g_totalsGates.clear();
		});
		for (const int ms : { 170, 670 }) {  // other mods fill row data shortly after the menu opens
			AfterMs(ms, [] {
				g_learnGate.Reset();
				g_totalsGates.clear();
				ScheduleTotals(2);
				ScheduleLearnLabels(2);
			});
		}
	}

	namespace
	{
		long long NowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		// After items moved: forget what was seen, fill every row again and redraw, whether or not anything looks changed.
		void ForcedPass(int a_atMs)
		{
			const auto ui = RE::UI::GetSingleton();
			if (!ui) {
				return;
			}
			g_totalsGates.clear();
			g_redraw = true;
			g_written = 0;
			bool open = false;
			try {
				for (const std::string_view name : { RE::InventoryMenu::MENU_NAME, RE::ContainerMenu::MENU_NAME, RE::BarterMenu::MENU_NAME, RE::GiftMenu::MENU_NAME }) {
					if (ui->IsMenuOpen(name)) {
						open = true;
						ApplyTotals(name);
					}
				}
			} catch (...) {
			}
			g_redraw = false;
			static std::atomic_int s_lines{ 0 };
			if (open && s_lines.fetch_add(1) < 60) {
				SKSE::log::info("[effects] items moved: list read again after {} ms, {} values written", a_atMs, g_written);
			}
		}

		void RunForcedPasses()
		{
			AfterMs(50, [] { ForcedPass(50); });
			AfterMs(250, [] {
				ForcedPass(250);
				g_moveWaiting = false;
				if (NowMs() - g_lastMoveMs.load() < 200) {  // more items moved while waiting
					OnItemsMoved();
				}
			});
		}
	}

	void OnItemsMoved()
	{
		const auto ui = RE::UI::GetSingleton();
		if (!ui || !(ui->IsMenuOpen(RE::InventoryMenu::MENU_NAME) || ui->IsMenuOpen(RE::ContainerMenu::MENU_NAME) ||
														ui->IsMenuOpen(RE::BarterMenu::MENU_NAME) || ui->IsMenuOpen(RE::GiftMenu::MENU_NAME))) {
			return;
		}
		g_lastMoveMs = NowMs();
		if (!g_moveWaiting.exchange(true)) {
			RunForcedPasses();
		}
	}

	namespace
	{
		std::vector<dick::LootRule> ReadLootRules()
		{
			std::vector<dick::LootRule> out;
			std::ifstream               in("Data/SKSE/Plugins/InventoryInjector/DICK.json", std::ios::binary);
			const auto                  doc = in ? nlohmann::json::parse(in, nullptr, false, true) : nlohmann::json();
			if (!doc.is_object() || !doc.contains("rules") || !doc["rules"].is_array()) {
				return out;
			}
			// a value is a string / number, a list, or { "anyOf": [...] }
			const auto strings = [](const nlohmann::json& a_v) {
				const auto list = a_v.is_object() && a_v.contains("anyOf") ? a_v["anyOf"] : a_v.is_array() ? a_v : nlohmann::json::array({ a_v });
				std::vector<std::string> result;
				for (const auto& v : list) {
					if (v.is_string()) {
						result.push_back(v.get<std::string>());
					}
				}
				return result;
			};
			const auto slot = [](const nlohmann::json& a_v) {
				const auto& v = a_v.is_array() && a_v.size() == 1 ? a_v[0] : a_v;
				const int   part = v.is_number_integer() ? v.get<int>() : 0;
				return part >= 30 && part <= 61 ? part : 0;
			};
			for (const auto& r : doc["rules"]) {
				if (!r.is_object() || !r.contains("match") || !r.contains("assign") || !r["assign"].contains("iconLabel")) {
					continue;
				}
				dick::LootRule rule;
				rule.label = r["assign"].value("iconLabel", "");
				bool usable = true;
				for (const auto& [key, value] : r["match"].items()) {
					std::vector<std::string>* list = key == "keywords"    ? &rule.keywords :
					                                 key == "weightClass" ? &rule.weights :
					                                 key == "formId"      ? &rule.formIds :
					                                 key == "subType"     ? &rule.subTypes :
					                                 key == "bookType"    ? &rule.bookTypes :
					                                 key == "actorValue"  ? &rule.actorValues :
					                                 key == "status"      ? &rule.statuses :
					                                                        nullptr;
					if (list) {
						*list = strings(value);
						usable = usable && !list->empty();
					} else if (key == "parts") {
						rule.part = slot(value);
						usable = usable && rule.part != 0;
					} else if (key == "mainPart") {
						rule.mainPart = slot(value);
						usable = usable && rule.mainPart != 0;
					} else if (key == "formType" && value.is_string()) {
						rule.formType = value.get<std::string>();
					} else {
						usable = false;  // needs something only the inventory knows
					}
				}
				for (auto& id : rule.formIds) {
					id = dick::NormalFormId(id);
				}
				if (usable && !rule.label.empty()) {
					out.push_back(std::move(rule));
				}
			}
			return out;
		}

		// The icon PNG Icon Injector shows for each iconLabel in the inventory and QuickLoot: its own label-only rules.
		std::map<std::string, std::string> ReadLabelIcons()
		{
			std::map<std::string, std::string>               icons;
			std::map<std::string, int>                       priorities;
			std::vector<std::filesystem::path>               files;
			std::error_code                                  ec;
			for (const auto& entry : std::filesystem::directory_iterator("Data/SKSE/Plugins/PNGIconInjector", ec)) {
				if (entry.path().extension() == ".json" && !entry.path().filename().string().starts_with("98_")) {
					files.push_back(entry.path());
				}
			}
			std::ranges::sort(files);
			for (const auto& path : files) {
				std::ifstream in(path, std::ios::binary);
				const auto    doc = in ? nlohmann::json::parse(in, nullptr, false, true) : nlohmann::json();
				if (!doc.is_object() || !doc.contains("rules") || !doc["rules"].is_array()) {
					continue;
				}
				for (const auto& r : doc["rules"]) {
					if (!r.is_object() || !r.contains("match") || !r.contains("icon") || !r["icon"].is_string() || !r["match"].is_object() ||
						r["match"].size() != 1 || !r["match"].contains("iconLabel")) {
						continue;
					}
					const auto& v = r["match"]["iconLabel"];
					const auto  list = v.is_object() && v.contains("anyOf") ? v["anyOf"] : v.is_array() ? v : nlohmann::json::array({ v });
					const int   priority = r.contains("priority") && r["priority"].is_number_integer() ? r["priority"].get<int>() : 50;
					for (const auto& label : list) {
						if (!label.is_string()) {
							continue;
						}
						const auto name = label.get<std::string>();
						if (const auto it = priorities.find(name); it == priorities.end() || priority >= it->second) {
							priorities[name] = priority;
							icons[name] = r["icon"].get<std::string>();
						}
					}
				}
			}
			return icons;
		}

		// Recent Loot does not use Inventory Injector, so DICK writes a PNG Icon Injector rule for every item its own rules give an icon.
		// PNG Icon Injector reads its rules before this runs, so a change shows from the next game start.
		// a_early: only these items (form ID -> the keyword DICK is about to give it), before the wheel mods and PNG Icon Injector
		// read their files; nothing else is touched.
		void WriteRecentLootRules(const std::map<RE::FormID, std::string>* a_early = nullptr)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto rules = ReadLootRules();
			if (!data) {
				return;
			}
			const auto                                      labelIcons = ReadLabelIcons();
			std::map<std::string, std::vector<std::string>> byIcon;
			std::map<std::string, std::string>              iconOf;  // label -> file, "" = none
			int                                             pieces = 0;
			std::map<std::string, std::string>              wheel;   // FID_ file name -> svg, for items DICK tagged while loading
			std::map<std::string, std::string>              svgOf;   // icon file -> svg

			const auto iconFor = [&](const std::string& a_label) -> const std::string& {
				if (const auto it = iconOf.find(a_label); it != iconOf.end()) {
					return it->second;
				}
				std::string     icon;
				std::error_code ec;
				const auto      stem = a_label.substr(0, a_label.find("__"));
				if (const auto it = labelIcons.find(a_label); it != labelIcons.end()) {
					icon = it->second;
				} else {
					for (const auto& name : { a_label, stem }) {
						if (std::filesystem::exists("Data/Interface/PNGIconInjector/base/" + name + ".svg", ec)) {
							icon = "base/" + name + ".svg";
							break;
						}
					}
				}
				return iconOf.emplace(a_label, std::move(icon)).first->second;
			};
			const auto add = [&](RE::TESForm* a_form, dick::LootItem a_item) {
				const auto file = a_form ? a_form->GetFile(0) : nullptr;
				const auto name = a_form ? a_form->GetName() : nullptr;
				if (!file || !name || !*name) {
					return;
				}
				// the plugin and number in the form ID, not the file that holds the record: they differ for injected records
				const auto formID = a_form->GetFormID();
				const bool light = (formID >> 24) == 0xFE;
				const auto owner = light ? data->LookupLoadedLightModByIndex(static_cast<std::uint16_t>((formID >> 12) & 0xFFF)) :
				                           data->LookupLoadedModByIndex(static_cast<std::uint8_t>(formID >> 24));
				if (!owner) {
					return;  // made while the game runs
				}
				const std::string plugin(owner->GetFilename());
				const auto        local = formID & (light ? 0xFFF : 0xFFFFFF);
				const auto        id = std::format("{}|0x{:X}", plugin, local);
				const auto        keywords = a_form->As<RE::BGSKeywordForm>();
				a_item.formId = dick::NormalFormId(id);
				const std::string* soon = nullptr;
				if (a_early) {
					const auto it = a_early->find(formID);
					if (it == a_early->end()) {
						return;
					}
					soon = &it->second;
				}
				auto label = dick::LootLabelFor(
					rules, [keywords, soon](const std::string& a_k) { return (soon && a_k == *soon) || (keywords && keywords->HasKeywordString(a_k)); }, a_item);
				// notes: SkyUI picks their icon itself, no DICK rule names it
				if (label.empty() && a_item.formType == "Book" && a_item.bookType.empty()) {
					label = "book_note";
				}
				// a "default_" label says DICK has nothing better: leave those to PNG Icon Injector's own rules
				if (label.empty() || label.starts_with("default_")) {
					return;
				}
				if (const auto& icon = iconFor(label); !icon.empty()) {
					byIcon[icon].push_back(id);
					++pieces;
					bool tagged = soon != nullptr;
					for (std::uint32_t i = 0; keywords && i < keywords->numKeywords && !tagged; ++i) {
						const auto             keyword = keywords->keywords[i];
						const std::string_view tag = keyword ? std::string_view(keyword->formEditorID.c_str()) : std::string_view{};
						tagged = std::ranges::any_of(std::array{ "DICK_Set_", "DICK_Name_", "DICK_Potion_", "DICK_Book_", "DICK_Misc_" },
							[tag](std::string_view a_prefix) { return tag.starts_with(a_prefix); });
					}
					if (tagged) {
						auto it = svgOf.find(icon);
						if (it == svgOf.end()) {
							std::ifstream     in("Data/Interface/PNGIconInjector/" + icon, std::ios::binary);
							const std::string text{ std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
							it = svgOf.emplace(icon, text.empty() ? text : dick::WheelSvg(text)).first;
						}
						if (!it->second.empty()) {
							wheel[std::format("FID_{}_0X{:X}.svg", plugin, local)] = it->second;
						}
					}
				}
			};
			const auto item = [](std::string_view a_formType) {
				dick::LootItem result;
				result.formType = a_formType;
				return result;
			};

			for (const auto armor : data->GetFormArray<RE::TESObjectARMO>()) {
				if (!armor) {
					continue;
				}
				auto       facts = item("Armor");
				const auto type = armor->GetArmorType();
				facts.slotMask = static_cast<std::uint32_t>(armor->GetSlotMask().underlying());
				facts.weight = type == RE::BIPED_MODEL::ArmorType::kLightArmor ? "Light" :
				               type == RE::BIPED_MODEL::ArmorType::kHeavyArmor ? "Heavy" :
				               armor->HasKeywordString("VendorItemJewelry") || armor->HasKeywordString("ArmorJewelry") ? "Jewelry" : "Clothing";
				add(armor, facts);
			}
			for (const auto weapon : data->GetFormArray<RE::TESObjectWEAP>()) {
				if (!weapon) {
					continue;
				}
				auto facts = item("Weapon");
				if (weapon->GetWeaponType() == RE::WEAPON_TYPE::kHandToHandMelee) {
					facts.subType = "Melee";
				}
				add(weapon, facts);
			}
			for (const auto book : data->GetFormArray<RE::TESObjectBOOK>()) {
				if (!book) {
					continue;
				}
				auto facts = item("Book");
				if (book->TeachesSpell() || book->HasKeywordString("VendorItemSpellTome")) {
					facts.subType = "SpellTome";
				}
				if (static_cast<std::uint32_t>(book->data.type.underlying()) != 0xFF) {
					facts.bookType = "Book";  // 0xFF = note or scroll
				}
				add(book, facts);
			}
			for (const auto potion : data->GetFormArray<RE::AlchemyItem>()) {
				if (!potion) {
					continue;
				}
				auto       facts = item("Potion");
				const auto effect = potion->GetCostliestEffectItem();
				const auto av = effect && effect->baseEffect ? effect->baseEffect->data.primaryAV : RE::ActorValue::kNone;
				if (av == RE::ActorValue::kResistMagic) {
					facts.actorValue = "MagicResist";
				}
				if (potion->IsFood()) {
					const auto sound = potion->data.consumptionSound;
					facts.subType = sound && sound->GetFormID() == 0xB6435 ? "Drink" : "Food";  // ITMPotionUse
				} else if (potion->IsPoison()) {
					facts.subType = "Poison";
				} else {
					// restore / resist potions have their own SkyUI type; everything else is a plain "Potion"
					using AV = RE::ActorValue;
					const bool own = av == AV::kHealth || av == AV::kMagicka || av == AV::kStamina || av == AV::kHealRate || av == AV::kMagickaRate ||
					                 av == AV::kStaminaRate || av == AV::kResistFire || av == AV::kResistShock || av == AV::kResistFrost;
					facts.subType = own ? "" : "Potion";
				}
				add(potion, facts);
			}
			for (const auto gem : data->GetFormArray<RE::TESSoulGem>()) {
				if (!gem) {
					continue;
				}
				auto       facts = item("SoulGem");
				const auto soul = gem->GetContainedSoul();
				facts.status = soul == RE::SOUL_LEVEL::kNone ? "Empty" : soul >= gem->GetMaximumCapacity() ? "Full" : "Partial";
				add(gem, facts);
			}
			const auto plain = [&](auto& a_forms, std::string_view a_formType) {
				for (const auto form : a_forms) {
					add(form, item(a_formType));
				}
			};
			plain(data->GetFormArray<RE::TESAmmo>(), "Ammo");
			plain(data->GetFormArray<RE::ScrollItem>(), "Scroll");
			plain(data->GetFormArray<RE::IngredientItem>(), "Ingredient");
			plain(data->GetFormArray<RE::TESObjectMISC>(), "MiscItem");
			plain(data->GetFormArray<RE::TESKey>(), "Key");
			plain(data->GetFormArray<RE::TESObjectLIGH>(), "Light");

			const std::filesystem::path path = "Data/SKSE/Plugins/PNGIconInjector/98_DICK-RecentLoot.json";
			if (a_early) {
				std::error_code mergeError;
				std::filesystem::create_directories(path.parent_path(), mergeError);
				const auto merged = dick::MergeIconRules(dick::ReadFile(path), byIcon);
				if (!merged.empty()) {
					std::ofstream(path, std::ios::binary) << merged;
				}
				const auto early = dick::SyncTaggedWheelIcons(".", wheel, "Data/SKSE/Plugins/DICK/cache/wheel-written.json", true);
				SKSE::log::info("[effects] early icons (piercings, armor_types.ini, coins): {} items, Recent Loot file {}, {} wheel files written",
					pieces, merged.empty() ? "unchanged" : "updated", early.written);
				return;
			}
			nlohmann::json doc{ { "version", 1 }, { "rules", nlohmann::json::array() } };
			for (const auto& [icon, forms] : byIcon) {
				// above every shipped PNG Icon Injector rule: these follow the inventory's own rules
				doc["rules"].push_back({ { "match", { { "form", forms } } }, { "priority", 80 }, { "icon", icon } });
			}
			const auto                  text = doc.dump(1);
			std::string                 old;
			if (std::ifstream in(path, std::ios::binary); in) {
				old.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
			}
			std::error_code ec;
			std::filesystem::create_directories(path.parent_path(), ec);
			if (old != text) {
				std::ofstream(path, std::ios::binary) << text;
			}
			SKSE::log::info("[effects] Recent Loot: icon rules for {} items{}", pieces, old != text ? ", used from the next game start" : "");
			const auto sync = dick::SyncTaggedWheelIcons(".", wheel, "Data/SKSE/Plugins/DICK/cache/wheel-written.json");
			SKSE::log::info("[effects] Wheeler / Orbit icons: {} tagged items, {} folders, {} files written, {} removed, {} left as shipped",
				wheel.size(), sync.folders, sync.written, sync.removed, sync.kept);
		}
	}

	// Potions that restore Health, Magicka and Stamina get the keyword DICK_Potion_WellBeing (their own icon): a rule can only
	// see a potion's first effect. Fortify effects use the same values but recover afterwards, so they do not count.
	void TagWellBeingPotions(RE::TESDataHandler* a_data, RE::BGSKeyword* a_keyword)
	{
		using Flag = RE::EffectSetting::EffectSettingData::Flag;
		int tagged = 0;
		for (const auto potion : a_data->GetFormArray<RE::AlchemyItem>()) {
			if (!potion || potion->IsFood() || potion->IsPoison()) {
				continue;
			}
			unsigned restores = 0;
			for (const auto effect : potion->effects) {
				const auto base = effect ? effect->baseEffect : nullptr;
				if (!base || base->data.flags.any(Flag::kRecover, Flag::kDetrimental)) {
					continue;
				}
				const auto av = base->data.primaryAV;
				restores |= av == RE::ActorValue::kHealth  ? 1u :
				            av == RE::ActorValue::kMagicka ? 2u :
				            av == RE::ActorValue::kStamina ? 4u :
				                                             0u;
			}
			if (restores == 7u && potion->AddKeyword(a_keyword)) {
				++tagged;
			}
		}
		SKSE::log::info("[effects] {} Well-being potions (restore all three)", tagged);
	}

	// Gives armor on spare slots a DICK_Name_<type> keyword from its name (dick/ArmorName.h). DICK.json rules turn it into type and icon;
	// a real type keyword on the item still wins, because those rules come later.
	// the game drops most editor IDs; powerofthree's Tweaks keeps them
	using GetEditorID = const char* (*)(std::uint32_t);
	GetEditorID TweaksEditorID()
	{
		const auto tweaks = REX::W32::GetModuleHandleW(L"po3_Tweaks");
		return tweaks ? reinterpret_cast<GetEditorID>(REX::W32::GetProcAddress(tweaks, "GetFormEditorID")) : nullptr;
	}

	// notes, and journals that are also recipes: DICK's own keywords, so all three lists agree
	void TagBooks(RE::TESDataHandler* a_data, RE::BGSKeyword* a_note, RE::BGSKeyword* a_journal)
	{
		const auto editorID = TweaksEditorID();
		int notes = 0, journals = 0;
		for (const auto book : a_data->GetFormArray<RE::TESObjectBOOK>()) {
			const auto name = book ? book->GetName() : nullptr;
			if (!name || !*name) {
				continue;
			}
			const char* id = editorID ? editorID(book->GetFormID()) : "";
			const std::string_view edid = id ? id : "";
			bool recipe = book->HasKeywordString("VendorItemRecipe"), other = book->HasKeywordString("VendorItemSpellTome") || book->TeachesSpell() || book->TeachesSkill();
			bool journal = book->HasKeywordString("OCF_BookTextJournal") || book->HasKeywordString("VendorItemJournal");
			for (const auto type : { "Alchemy", "Cooking", "Crafting", "Daedric", "Spider" }) {
				recipe = recipe || book->HasKeywordString(std::string("OCF_BookTextRecipe_") + type);
			}
			for (const auto type : { "OCF_BookTextMap", "IconMap", "OCF_BookTextMissive", "OCF_BookTextSkill", "OCF_BookTextScroll" }) {
				other = other || book->HasKeywordString(type);
			}
			journal = journal || dick::IsJournalName(edid, name);
			if (journal && recipe) {
				journals += book->AddKeyword(a_journal) ? 1 : 0;
			} else if (!journal && !recipe && !other && dick::IsNoteName(edid, name)) {
				notes += book->AddKeyword(a_note) ? 1 : 0;
			}
		}
		SKSE::log::info("[effects] {} notes and {} recipe journals tagged (editor IDs: {})", notes, journals, editorID ? "yes" : "no, names only");
	}

	template <class Fn>
	void ForEachCoin(RE::TESDataHandler* a_data, Fn&& a_fn)
	{
		if (const auto editorID = TweaksEditorID()) {
			for (const auto item : a_data->GetFormArray<RE::TESObjectMISC>()) {
				const char* id = item ? editorID(item->GetFormID()) : nullptr;
				if (id && dick::IsCoinEditorID(id)) {
					a_fn(item);
				}
			}
		}
		for (const auto local : dick::kCoinsInUpdate) {
			if (const auto coin = a_data->LookupForm<RE::TESObjectMISC>(local, "Update.esm")) {
				a_fn(coin);
			}
		}
		if (const auto coin = a_data->LookupForm<RE::TESObjectMISC>(dick::kCoinInBSAssets, "BSAssets.esm")) {
			a_fn(coin);
		}
	}

	void TagCoins(RE::TESDataHandler* a_data, RE::BGSKeyword* a_keyword)
	{
		int tagged = 0;
		ForEachCoin(a_data, [&](RE::TESObjectMISC* a_coin) { tagged += a_coin->AddKeyword(a_keyword) ? 1 : 0; });
		SKSE::log::info("[effects] {} coins tagged", tagged);
	}

	dick::ArmorOverrides ReadArmorOverrides(int* a_bad)
	{
		std::ifstream file("Data/SKSE/Plugins/DICK/armor_types.ini", std::ios::binary);
		if (!file) {
			return {};
		}
		const std::string text{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
		return dick::ParseArmorOverrides(text, a_bad);
	}

	bool IsPiercing(RE::TESObjectARMO* a_armor, const char* a_name, GetEditorID a_editorID)
	{
		const char* id = a_editorID ? a_editorID(a_armor->GetFormID()) : "";
		const auto  file = a_armor->GetFile(0);
		return dick::IsBodyPiercing(id ? id : "", a_name, file ? file->GetFilename() : "", static_cast<std::uint32_t>(a_armor->GetSlotMask().underlying()));
	}

	// Wheeler, Orbit Menu and PNG Icon Injector read their files while the game loads, before Keyword Item Distributor is done.
	// What does not depend on its keywords is written now, so those icons are right on the first start.
	void WriteEarlyIcons()
	{
		const auto data = RE::TESDataHandler::GetSingleton();
		if (!data) {
			return;
		}
		int        bad = 0;
		const auto own = ReadArmorOverrides(&bad);
		const auto editorID = TweaksEditorID();
		std::map<RE::FormID, std::string> soon;
		for (const auto armor : data->GetFormArray<RE::TESObjectARMO>()) {
			const auto name = armor ? armor->GetName() : nullptr;
			if (!name || !*name) {
				continue;
			}
			if (const auto mine = dick::ArmorOverrideFor(name, own); !mine.empty()) {
				soon.emplace(armor->GetFormID(), std::format("DICK_Set_{}", mine));
			} else if (IsPiercing(armor, name, editorID)) {
				soon.emplace(armor->GetFormID(), "DICK_Set_Piercing");
			}
		}
		ForEachCoin(data, [&](RE::TESObjectMISC* a_coin) { soon.emplace(a_coin->GetFormID(), "DICK_Misc_Coin"); });
		try {
			WriteRecentLootRules(&soon);
		} catch (const std::exception& e) {
			SKSE::log::warn("[effects] early icons not written: {}", e.what());
		}
	}

	void TagArmorByName()
	{
		const auto data = RE::TESDataHandler::GetSingleton();
		const auto factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::BGSKeyword>();
		if (!data || !factory) {
			return;
		}
		std::map<std::string, RE::BGSKeyword*, std::less<>> keywords;
		int                                                 tagged = 0, byUser = 0, piercings = 0;
		dick::ArmorOverrides                                own;
		const std::filesystem::path ownPath = "Data/SKSE/Plugins/DICK/armor_types.ini";
		std::error_code             pathError;
		if (!std::filesystem::exists(ownPath, pathError) && !pathError) {
			std::filesystem::create_directories(ownPath.parent_path(), pathError);
			std::ofstream(ownPath) << dick::kArmorOverrideTemplate;
			SKSE::log::info("[effects] armor_types.ini created with examples");
		}
		{
			int bad = 0;
			own = ReadArmorOverrides(&bad);
			SKSE::log::info("[effects] armor_types.ini: {} lines read, {} not understood", own.size(), bad);
		}
		const auto editorID = TweaksEditorID();
		for (const auto armor : data->GetFormArray<RE::TESObjectARMO>()) {
			const auto name = armor ? armor->GetName() : nullptr;
			if (!name || !*name) {
				continue;
			}
			// the user's line wins over everything; a real type keyword on the item wins over its name
			auto       mine = dick::ArmorOverrideFor(name, own);
			bool       piercing = false;
			// a body piercing beats the item's own type keywords (OCF often calls them rings), but not the user
			if (mine.empty()) {
				if (IsPiercing(armor, name, editorID)) {
					mine = "Piercing";
					piercing = true;
				}
			}
			auto type = mine;
			if (mine.empty() && !std::ranges::any_of(dick::kTypeKeywords, [&](std::string_view a_k) { return armor->HasKeywordString(a_k); })) {
				type = dick::ArmorTagFor(name, static_cast<std::uint32_t>(armor->GetSlotMask().underlying()));
			}
			if (type.empty()) {
				continue;
			}
			const auto id = std::format("DICK_{}_{}", mine.empty() ? "Name" : "Set", type);
			auto       it = keywords.find(id);
			if (it == keywords.end()) {
				const auto keyword = factory->Create();
				if (!keyword) {
					return;
				}
				keyword->formEditorID = id;
				data->GetFormArray<RE::BGSKeyword>().push_back(keyword);
				it = keywords.emplace(id, keyword).first;
			}
			if (armor->AddKeyword(it->second)) {
				++(piercing ? piercings : mine.empty() ? tagged : byUser);
			}
		}
		SKSE::log::info("[effects] armor names: {} pieces typed by name, {} by armor_types.ini, {} body piercings", tagged, byUser, piercings);
		if (const auto keyword = factory->Create()) {
			keyword->formEditorID = "DICK_Potion_WellBeing";
			data->GetFormArray<RE::BGSKeyword>().push_back(keyword);
			TagWellBeingPotions(data, keyword);
		}
		const auto note = factory->Create(), journal = factory->Create();
		if (note && journal) {
			note->formEditorID = "DICK_Book_Note";
			journal->formEditorID = "DICK_Book_Journal";
			data->GetFormArray<RE::BGSKeyword>().push_back(note);
			data->GetFormArray<RE::BGSKeyword>().push_back(journal);
			TagBooks(data, note, journal);
		}
		if (const auto coin = factory->Create()) {
			coin->formEditorID = "DICK_Misc_Coin";
			data->GetFormArray<RE::BGSKeyword>().push_back(coin);
			TagCoins(data, coin);
		}
		try {
			WriteRecentLootRules();
		} catch (const std::exception& e) {
			SKSE::log::warn("[effects] Recent Loot rules not written: {}", e.what());
		}
	}

	void ScheduleTotals(int a_retries)
	{
		if (g_totalsPending.exchange(true)) {
			return;
		}
		const auto tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			g_totalsPending = false;
			return;
		}
		tasks->AddUITask([a_retries]() {
			g_totalsPending = false;
			try {
				int  best = -2;
				for (const std::string_view name : { RE::InventoryMenu::MENU_NAME, RE::ContainerMenu::MENU_NAME, RE::BarterMenu::MENU_NAME, RE::GiftMenu::MENU_NAME, RE::CraftingMenu::MENU_NAME }) {
					best = (std::max)(best, ApplyTotals(name));
				}
				if (best == -1 && a_retries > 0) {
					ScheduleTotals(a_retries - 1);
				}
				// The crafting item card and SkyUI's row data settle a few frames after an input: look again twice (beta21).
				if (a_retries >= 2) {
					if (const auto ui = RE::UI::GetSingleton(); ui && ui->IsMenuOpen(RE::CraftingMenu::MENU_NAME)) {
						Later(8, [] { ScheduleTotals(1); });
						Later(30, [] { ScheduleTotals(1); });
					}
				}
			} catch (...) {
			}
		});
	}

	void LoadLabelCache()
	{
		try {
			std::ifstream in(LabelCachePath());
			if (!in) {
				return;
			}
			const auto doc = nlohmann::json::parse(in, nullptr, false);
			if (doc.is_object() && doc.contains("labels") && doc["labels"].is_object()) {
				for (auto it = doc["labels"].begin(); it != doc["labels"].end(); ++it) {
					if (it.value().is_string()) {
						g_itemLabels[it.key()] = it.value().get<std::string>();
					}
				}
			}
			SKSE::log::info("[effects] Loaded {} cached item icon labels", g_itemLabels.size());
		} catch (...) {
		}
	}

	void ScheduleLearnLabels(int a_retries)
	{
		if (!GetConfig().applyToMenu || g_learnPending.exchange(true)) {
			return;
		}
		const auto tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			g_learnPending = false;
			return;
		}
		tasks->AddUITask([a_retries]() {
			g_learnPending = false;
			try {
				const auto result = LearnLabels();
				if (result < 0 && a_retries > 0) {
					ScheduleLearnLabels(a_retries - 1);
				}
			} catch (...) {
			}
		});
	}

	void ScheduleLearnSpellLabels(int a_retries)
	{
		if (!SpellDumpFlag() || g_spellPending.exchange(true)) {
			return;
		}
		const auto tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			g_spellPending = false;
			return;
		}
		tasks->AddUITask([a_retries]() {
			g_spellPending = false;
			try {
				const auto result = LearnSpellLabels();
				if (result < 0 && a_retries > 0) {
					ScheduleLearnSpellLabels(a_retries - 1);
				}
			} catch (...) {
			}
		});
	}
}
