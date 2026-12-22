// DICK: sort menu + Active Effects (the former DAEDRA plugin, now module "effects"). One DLL, one entry point, one log (DICK.log).
// Sort menu: applies the MCM Helper menu "DICK" to SkyUI's config.txt (sort chains, columns) and to the weapon icon files.
// No Papyrus, no ESP. MCM Helper writes Data/MCM/Settings/DICK.ini whenever an option changes; this plugin watches that file.
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

#include <filesystem>
#include <spdlog/sinks/basic_file_sink.h>

#include "dick/EffectSettings.h"
#include "dick/SortRender.h"

#include "Effects.h"

namespace
{
	namespace fs = std::filesystem;
	constexpr auto kName = "DICK";

	const fs::path kDefaults = "Data/MCM/Config/DICK/settings.ini";
	const fs::path kUser = "Data/MCM/Settings/DICK.ini";
	const fs::path kBase = "Data/SKSE/Plugins/DICK/config.base.txt";
	const fs::path kProfiles = "Data/SKSE/Plugins/DICK/profiles.json";
	const fs::path kRuleSets = "Data/SKSE/Plugins/DICK/rulesets/sets.json";
	const fs::path kWheelSets = "Data/SKSE/Plugins/DICK/rulesets/wheel.json";
	const fs::path kConfig = "Data/Interface/skyui/config.txt";
	const fs::path kIconBase = "Data/Interface/PNGIconInjector/base";
	const fs::path kIconVariants = "Data/Interface/PNGIconInjector/DICK_variants";

	std::mutex g_lock;

	void InitLog()
	{
		auto dir = SKSE::log::log_directory();
		if (!dir) {
			return;
		}
		try {
			auto path = *dir / (std::string(kName) + ".log");
			{  // keep the previous session's log as DICK.previous.log, so a test log is not lost when the game restarts
				std::error_code ec;
				const auto      prev = *dir / (std::string(kName) + ".previous.log");
				if (std::filesystem::exists(path, ec)) {
					std::filesystem::remove(prev, ec);
					std::filesystem::rename(path, prev, ec);
				}
			}
			auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path.string(), true);
			auto log = std::make_shared<spdlog::logger>("dick", std::move(sink));
			log->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
			log->set_level(spdlog::level::info);
			log->flush_on(spdlog::level::info);
			spdlog::set_default_logger(std::move(log));
		} catch (...) {
		}
	}

	dick::Ini LoadSettings()
	{
		dick::Ini ini;
		bool      ok = false;
		auto      text = dick::ReadFile(kDefaults, &ok);
		if (ok) {
			ini = dick::Ini::Parse(text);
		}
		text = dick::ReadFile(kUser, &ok);
		if (ok) {
			ini.Overlay(dick::Ini::Parse(text));
		}
		return ini;
	}

	// Icon rule sets: each set's rule files hold the master content (on) or an empty rule list (off). Applies after the next game start.
	// The Active Effects set follows the Active Effects switch (Effects/bActiveEffectIcons); the others use [IconSets] bSet_<key> (default on).
	void SyncIconSets(const dick::Ini& a_settings, const char* a_reason)
	{
		bool       ok = false;
		const auto text = dick::ReadFile(kRuleSets, &ok);
		if (!ok) {
			return;  // no rule sets installed (older install)
		}
		const auto manifest = nlohmann::json::parse(text, nullptr, false);
		if (manifest.is_discarded()) {
			SKSE::log::warn("[{}] {} is not valid JSON; icon sets unchanged", a_reason, kRuleSets.string());
			return;
		}
		const bool effectsOn = dick::EffectSettings::From(a_settings).effectTypeIcons;
		std::vector<std::string> changed, warnings;
		dick::SyncRuleSets(".", manifest, [&](const std::string& k) {
			return k == "effects" ? effectsOn : a_settings.GetInt("IconSets/bSet_" + k, 1) != 0;
		}, &changed, &warnings);
		// Wheeler / Orbit Menu icon files follow the same switches
		bool       wheelOk = false;
		const auto wheelText = dick::ReadFile(kWheelSets, &wheelOk);
		if (wheelOk) {
			const auto wheel = nlohmann::json::parse(wheelText, nullptr, false);
			if (wheel.is_discarded()) {
				warnings.push_back(kWheelSets.string() + " is not valid JSON; wheel icons unchanged");
			} else {
				dick::SyncWheelIcons(".", wheel, [&](const std::string& k) {
					return k == "effects" ? effectsOn : a_settings.GetInt("IconSets/bSet_" + k, 1) != 0;
				}, &changed, &warnings);
			}
		}
		for (const auto& w : warnings) {
			SKSE::log::warn("[{}] {}", a_reason, w);
		}
		for (const auto& c : changed) {
			SKSE::log::info("[{}] {}", a_reason, c);
		}
		if (!changed.empty()) {
			SKSE::log::info("[{}] icon sets: {} files switched (applies after the next game start)", a_reason, changed.size());
		}
	}

	void Apply(const char* a_reason)
	{
		std::lock_guard<std::mutex> guard(g_lock);
		try {
			const auto settings = LoadSettings();
			// Active Effects module: live values (atomics) and the "reload rules now" edge trigger.
			dick::fx::plugin::ApplySettings(dick::EffectSettings::From(settings));
			dick::fx::plugin::CheckResetSwitches(settings);
			dick::fx::plugin::CheckInstallDefaults(settings);
			SyncIconSets(settings, a_reason);
			bool       ok = false;
			const auto base = dick::ReadFile(kBase, &ok);
			if (!ok) {
				SKSE::log::error("[{}] {} not found; sort menu inactive", a_reason, kBase.string());
				return;
			}
			const auto profiles = nlohmann::json::parse(dick::ReadFile(kProfiles, &ok), nullptr, false);
			if (!ok || profiles.is_discarded()) {
				SKSE::log::error("[{}] {} missing or not valid JSON; sort menu inactive", a_reason, kProfiles.string());
				return;
			}
			std::vector<std::string> warnings;
			const auto               text = dick::RenderConfig(base, profiles, settings, &warnings);
			for (const auto& w : warnings) {
				SKSE::log::warn("{}", w);
			}
			const auto current = dick::ReadFile(kConfig, &ok);
			if (!ok || current != text) {
				if (dick::WriteFileInPlace(kConfig, text)) {
					SKSE::log::info("[{}] wrote {}", a_reason, kConfig.string());
				} else {
					SKSE::log::error("[{}] cannot write {}", a_reason, kConfig.string());
				}
			}
			const int weight = settings.GetInt("icons/uweaponiconweight", 0);
			const auto variant = kIconVariants / (weight == 1 ? "bold" : "standard");
			std::vector<std::string> iconWarnings;
			const int                n = dick::SyncIcons(variant, kIconBase, &iconWarnings);
			for (const auto& w : iconWarnings) {
				SKSE::log::warn("{}", w);
			}
			if (n > 0) {
				SKSE::log::info("[{}] weapon icons: {} files switched to '{}' (applies after the next game start)", a_reason, n, weight == 1 ? "bold" : "standard");
			}
		} catch (const std::exception& e) {
			SKSE::log::error("[{}] failed: {}", a_reason, e.what());
		} catch (...) {
			SKSE::log::error("[{}] failed", a_reason);
		}
	}

	void WatchSettings()
	{
		std::error_code ec;
		auto            last = fs::last_write_time(kUser, ec);
		bool            had = !ec;
		for (;;) {
			std::this_thread::sleep_for(std::chrono::milliseconds(750));
			dick::fx::plugin::TickReset();
			ec.clear();
			const auto now = fs::last_write_time(kUser, ec);
			const bool has = !ec;
			if (has && (!had || now != last)) {
				last = now;
				Apply("menu change");
			}
			had = has;
		}
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kDataLoaded:
			Apply("startup");  // also loads the Active Effects settings (log level, strict) before the module starts
			dick::fx::plugin::OnDataLoaded();
			std::thread(WatchSettings).detach();
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
			Apply("load game");
			dick::fx::plugin::OnSaveLoaded();
			break;
		case SKSE::MessagingInterface::kNewGame:
			dick::fx::plugin::OnSaveLoaded();
			break;
		default:
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	InitLog();
	SKSE::log::info("DICK {} starting: sort menu + Active Effects (runtime {})", DICK_VERSION_STR, a_skse->RuntimeVersion().string());
	if (const auto messaging = SKSE::GetMessagingInterface()) {
		messaging->RegisterListener(OnMessage);
	} else {
		SKSE::log::error("Messaging interface unavailable; plugin stays idle");
	}
	return true;
}

SKSEPluginInfo(
	.Version = REL::Version{ 1, 0, 0, 0 },  // keep in sync with DICK_VERSION_STR (CMakeLists.txt)
	.Name = "DICK"sv,
	.Author = "DarkAttentater"sv,
	.StructCompatibility = SKSE::StructCompatibility::Dependent,
	.RuntimeCompatibility = SKSE::PluginDeclaration::RuntimeCompatibility(SKSE::VersionIndependence::AddressLibrary, true),
	.MinimumSKSEVersion = REL::Version{ 0, 0, 0, 0 })
