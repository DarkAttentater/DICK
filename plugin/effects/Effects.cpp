#include "Effects.h"

#include <memory>
#include <mutex>

#include "dick_fx/TypeClass.h"

namespace dick::fx::plugin
{
	namespace
	{
		// Rules live in a folder of their own: Engine::LoadDirectory reads every top-level .json it finds, and
		// Data/SKSE/Plugins/DICK/ itself holds profiles.json (sort data).
		constexpr auto kRulesDir = "Data/SKSE/Plugins/DICK/Effects";

		std::mutex               g_triggerLock;
		std::mutex               g_typeLock;
		std::shared_ptr<const TypeRules> g_typeRules = std::make_shared<TypeRules>(DefaultTypeRules());
		constexpr auto kTypeFile = "Data/SKSE/Plugins/DICK/effect-types.json";
		dick::ReloadTrigger      g_reloadTrigger;

		void LogDiagnostics(const Diagnostics& a_diag)
		{
			for (const auto& d : a_diag) {
				switch (d.severity) {
				case Severity::Info:
					SKSE::log::info("[effects] {}", d.text);
					break;
				case Severity::Warn:
					SKSE::log::warn("[effects] {}", d.text);
					break;
				case Severity::Error:
					SKSE::log::error("[effects] {}", d.text);
					break;
				}
			}
		}

		spdlog::level::level_enum ToSpdlog(int a_level)
		{
			switch (a_level) {
			case 0:
				return spdlog::level::trace;
			case 1:
				return spdlog::level::debug;
			case 3:
				return spdlog::level::warn;
			case 4:
				return spdlog::level::err;
			default:
				return spdlog::level::info;
			}
		}
	}

	const char* IconModeName(int a_mode)
	{
		return a_mode == 0 ? "source icons" : a_mode == 1 ? "effect icons" : "off (SkyUI default icons)";
	}

	Config& GetConfig()
	{
		static Config config;
		return config;
	}

	std::shared_ptr<const TypeRules> GetTypeRules()
	{
		std::lock_guard l(g_typeLock);
		return g_typeRules;
	}

	void LoadTypeRules()
	{
		TypeRules rules = DefaultTypeRules();
		bool      ok = false;
		const auto text = dick::ReadFile(kTypeFile, &ok);
		if (ok) {
			std::string error;
			auto        user = ParseTypeRules(text, error);
			if (!error.empty()) {
				SKSE::log::warn("[effects] {}: {}", kTypeFile, error);
			} else {
				SKSE::log::info("[effects] {} extra Type column rules loaded from {}", user.rules.size(), kTypeFile);
				rules = Combine(user, rules);
			}
		}
		std::lock_guard l(g_typeLock);
		g_typeRules = std::make_shared<TypeRules>(std::move(rules));
	}

	Engine& GetEngine()
	{
		static Engine engine;
		return engine;
	}

	void ApplySettings(const dick::EffectSettings& a_s)
	{
		auto& cfg = GetConfig();
		cfg.logLevel = a_s.logLevel;
		cfg.logMatches = a_s.logMatches;
		cfg.dumpActiveEffects = a_s.dumpActiveEffects;
		cfg.strict = a_s.strict;
		static std::atomic<int> s_lastApply{ -1 };
		if (s_lastApply.exchange(a_s.effectIconMode) != a_s.effectIconMode) {
			SKSE::log::info("[effects] Active Effects icons: {}", IconModeName(a_s.effectIconMode));
		}
		cfg.applyToMenu = a_s.applyToMenu;
		cfg.effectIconMode = a_s.effectIconMode;
		cfg.iconMimicType = a_s.iconMimicType;
		cfg.enchantIcons = a_s.enchantIcons;
		static std::atomic<int> s_lastPerf{ -1 };
		if (s_lastPerf.exchange(a_s.performanceMode) != static_cast<int>(a_s.performanceMode)) {
			SKSE::log::info("[effects] Performance Mode: {}", a_s.performanceMode ? "on" : "off");
		}
		cfg.performanceMode = a_s.performanceMode;
		cfg.reloadKey = a_s.reloadKey > 0 ? static_cast<std::uint32_t>(a_s.reloadKey) : 0u;
		cfg.dumpKey = a_s.dumpKey > 0 ? static_cast<std::uint32_t>(a_s.dumpKey) : 0u;
		spdlog::set_level(ToSpdlog(a_s.logLevel));  // thread-safe

		bool fire = false;
		{
			std::lock_guard l(g_triggerLock);
			fire = g_reloadTrigger.Update(a_s.reloadCounter);
		}
		if (fire) {
			SKSE::log::info("[effects] reload requested from the menu");
			if (const auto tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask([] { ReloadRules(); });  // engine and menu work stay on the game thread
			}
		}
	}

	void ReloadRules()
	{
		try {
			LoadTypeRules();
			const auto diag = GetEngine().LoadDirectory(kRulesDir, ParseOptions{ GetConfig().strict.load() });
			LogDiagnostics(diag);
			SKSE::log::info("[effects] rules loaded: {} (from {})", GetEngine().RuleCount(), kRulesDir);
		} catch (const std::exception& e) {
			SKSE::log::error("[effects] rule reload failed: {}", e.what());
		} catch (...) {
			SKSE::log::error("[effects] rule reload failed");
		}
	}

	void OnDataLoaded()
	{
		try {
			InstallSinks();
			// after every other plugin's data-loaded step, so keywords that KID hands out are already on the items
		WriteEarlyIcons();
		if (const auto tasks = SKSE::GetTaskInterface()) {
			tasks->AddTask([] { TagArmorByName(); });
		} else {
			TagArmorByName();
		}
			LoadLabelCache();
			ReloadRules();
		} catch (...) {
		}
	}

	void OnSaveLoaded()
	{
		try {
			GetEngine().ClearCache();
		} catch (...) {
		}
	}
}
