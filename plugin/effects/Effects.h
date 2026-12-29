#pragma once
// Active Effects module (formerly the DAEDRA plugin). Lives inside DICK.dll: one entry point (src/main.cpp), one log (DICK.log).

#include <atomic>
#include <memory>

#include "dick_fx/Engine.h"
#include "dick_fx/TypeClass.h"
#include "dick/EffectSettings.h"

#include "RE/Skyrim.h"
#include "SKSE/SKSE.h"

namespace dick::fx::plugin
{
	// Live values. Written by DICK's settings poll thread, read by the game thread (menu and input sinks): all atomic.
	struct Config
	{
		std::atomic<int>           logLevel{ 2 };  // 0 trace .. 4 error
		std::atomic<bool>          logMatches{ false };
		std::atomic<bool>          dumpActiveEffects{ false };  // dump on every Magic menu open
		std::atomic<bool>          strict{ false };             // read when rules are (re)loaded
		std::atomic<int>           effectIconMode{ 0 };         // 0 source icons, 1 effect icons, 2 off
		std::atomic<bool>          applyToMenu{ true };         // false: the module only loads rules
		std::atomic<bool>          performanceMode{ false };    // read item lists only when they changed
		std::atomic<bool>          enchantIcons{ false };        // Enchantment tab icon labels
		std::atomic<bool>          iconMimicType{ true };       // iconFrom* also copies the item's form type and keywords onto the row
		std::atomic<std::uint32_t> reloadKey{ 0 };              // DirectInput scan code, 0 = off
		std::atomic<std::uint32_t> dumpKey{ 0 };                // DirectInput scan code, 0 = off
	};

	[[nodiscard]] Config& GetConfig();
	[[nodiscard]] const char* IconModeName(int a_mode);

	// Called by DICK with the merged MCM settings (defaults + user ini). Safe from any thread; the first call only sets the
	// baseline of the "reload rules now" trigger, later changes of that value queue ReloadRules() on the game thread.
	void ApplySettings(const dick::EffectSettings& a_settings);

	// Lifecycle, called from DICK's single message handler on the game thread.
	void OnDataLoaded();    // kDataLoaded: sinks, label cache, rules
	void OnSaveLoaded();    // kPostLoadGame / kNewGame

	[[nodiscard]] Engine& GetEngine();
	void                  ReloadRules();  // game thread only (also re-reads the Type column rules)
	[[nodiscard]] std::shared_ptr<const TypeRules> GetTypeRules();

	// Adapter: game record -> plain facts. Returns false when the effect is unusable.
	bool BuildFacts(RE::ActiveEffect* a_effect, Facts& a_facts);
	FormKey MakeFormKey(const RE::TESForm* a_form);

	// Diagnostics
	void DumpActiveEffects(const char* a_reason);
	void DumpMenuStructure();
	void DumpCraftingStructure();
	void LogMagicCategories();

	// Queues a pass over the open Magic menu's Active Effects rows (retries while the list is still empty).
	void ScheduleApply(int a_retries);
	// Inventory menu: learn the icon label SkyUI / Inventory Injector gave each armor and weapon, for iconFromWorn.
	void ScheduleLearnLabels(int a_retries);
	void ScheduleLearnSpellLabels(int a_retries);  // developer dump of the Magic menu spell icon labels (flag file), see Apply.cpp
	void OnItemsMoved();                 // 1.0.1: something changed container while an item menu is open: read the list again
	void WriteEarlyIcons();              // 1.0.1: icon files that must exist before the wheel mods and PNG Icon Injector read them
	void TagArmorByName();               // 1.0.1: type keyword from the name for armor on spare body slots
	void RequestListRefresh();           // on menu open: forget what was seen and look again
	void ScheduleTotals(int a_retries);  // fills infoTotalValue / infoTotalWeight on item rows
	void LoadLabelCache();
	void DumpValue(const char* a_label, const RE::GFxValue& a_value, int a_maxDepth, int a_maxLines);
	void RequestRowReport();  // ask for one detailed per-row report on the next apply pass

	// Reset switches of the MCM menu: any change of a [Reset] value sets that page's settings back to their defaults through MCM Helper.
	void CheckResetSwitches(const dick::Ini& a_settings);
	void CheckInstallDefaults(const dick::Ini& a_settings);
	void TickReset();

	void InstallSinks();
}
