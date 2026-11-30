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

	// The icon pack's effect-type icon rules (PNG Icon Injector reads *.json in this folder at game start). Off = renamed to *.json.off.
	void SyncEffectRules(bool a_on)
	{
		static const char* const kRules[] = { "21_Dark-Effect-Types.json", "26_Dark-ActiveEffects.json", "28_Dark-Skill-Perk-Effects.json", "30_Dark-Effects-Remaining.json" };
		const fs::path           dir = "Data/SKSE/Plugins/PNGIconInjector";
		int                      changed = 0;
		std::error_code          ec;
		for (const auto* name : kRules) {
			const auto on = dir / name;
			const auto off = dir / (std::string(name) + ".off");
			if (a_on) {
				if (fs::exists(off, ec)) {
					if (fs::exists(on, ec)) {
						fs::remove(off, ec);  // a newer copy was installed meanwhile
					} else {
						fs::rename(off, on, ec);
						changed += ec ? 0 : 1;
					}
				}
			} else if (fs::exists(on, ec)) {
				fs::remove(off, ec);
				fs::rename(on, off, ec);
				changed += ec ? 0 : 1;
			}
		}
		if (changed > 0) {
			SKSE::log::info("[effects] effect-type icon rules switched {} ({} files; applies after the next game start)", a_on ? "on" : "off", changed);
		}
	}

	void Apply(const char* a_reason)
	{
		std::lock_guard<std::mutex> guard(g_lock);
		try {
			const auto settings = LoadSettings();
			// Active Effects module: live values (atomics) and the "reload rules now" edge trigger.
			daedra::plugin::ApplySettings(dick::EffectSettings::From(settings));
			daedra::plugin::CheckResetSwitches(settings);
			daedra::plugin::CheckInstallDefaults(settings);
			SyncEffectRules(dick::EffectSettings::From(settings).effectTypeIcons);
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
			daedra::plugin::TickReset();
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
			daedra::plugin::OnDataLoaded();
			std::thread(WatchSettings).detach();
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
			Apply("load game");
			daedra::plugin::OnSaveLoaded();
			break;
		case SKSE::MessagingInterface::kNewGame:
			daedra::plugin::OnSaveLoaded();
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
	.Version = REL::Version{ 0, 12, 1, 0 },  // keep in sync with DICK_VERSION_STR (CMakeLists.txt)
	.Name = "DICK"sv,
	.Author = "DarkAttentater"sv,
	.StructCompatibility = SKSE::StructCompatibility::Dependent,
	.RuntimeCompatibility = SKSE::PluginDeclaration::RuntimeCompatibility(SKSE::VersionIndependence::AddressLibrary, true),
	.MinimumSKSEVersion = REL::Version{ 0, 0, 0, 0 })
