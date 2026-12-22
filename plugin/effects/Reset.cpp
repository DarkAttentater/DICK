#include "Effects.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <mutex>
#include <nlohmann/json.hpp>
#include <unordered_map>

// "Reset to defaults" switches. A switch is an ordinary MCM toggle ([Reset] in the user ini); flipping it (either direction) asks
// MCM Helper to set every setting listed for that page in Data/SKSE/Plugins/DICK/reset.json back to its default. The values are
// written by MCM Helper itself (MCM_ConfigBase.SetModSetting*, the calls other mods' reset buttons use); DICK never writes the ini.
namespace dick::fx::plugin
{
	namespace
	{
		constexpr auto kManifest = "Data/SKSE/Plugins/DICK/reset.json";
		constexpr auto kEsp = "DICK.esp";
		constexpr std::uint32_t kQuestLocalId = 0x800;

		struct SwitchState
		{
			bool seen = false;
			bool busy = false;   // the switch is still ticked: waiting for it to be put back to unticked
			bool armed = false;  // ticked: the reset runs when the menus close; unticking before then cancels it
			std::string name, id;
			nlohmann::json items;
		};
			std::mutex                                  g_lock;
		std::unordered_map<std::string, SwitchState> g_switches;

		RE::BSTSmartPointer<RE::BSScript::Object> FindConfig()
		{
			RE::BSTSmartPointer<RE::BSScript::Object> obj;
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto quest = data ? data->LookupForm<RE::TESQuest>(kQuestLocalId, kEsp) : nullptr;
			if (!vm || !quest) {
				return obj;
			}
			const auto policy = vm->GetObjectHandlePolicy();
			const auto handle = policy ? policy->GetHandleForObject(static_cast<RE::VMTypeID>(quest->GetFormType()), quest) : 0;
			if (handle) {
				vm->FindBoundObject(handle, "MCM_ConfigBase", obj);
			}
			return obj;
		}

		bool ApplyItems(const std::string& a_name, const nlohmann::json& a_items, const std::vector<std::string>& a_untick, bool a_quiet = false)
		{
			auto obj = FindConfig();
			if (!obj) {
				SKSE::log::warn("[reset] cannot reach the DICK MCM quest yet (DICK.esp not loaded?); nothing changed");
				return false;
			}
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
			int sent = 0;
			for (const auto& it : a_items) {
				const std::string id = it.value("id", "");
				const std::string type = it.value("type", "");
				if (id.empty() || !it.contains("value")) {
					continue;
				}
				bool ok = false;
				if (type == "bool") {
					ok = vm->DispatchMethodCall(obj, "SetModSettingBool", RE::MakeFunctionArguments(RE::BSFixedString(id), it["value"].get<bool>()), none);
				} else if (type == "int") {
					ok = vm->DispatchMethodCall(obj, "SetModSettingInt", RE::MakeFunctionArguments(RE::BSFixedString(id), it["value"].get<std::int32_t>()), none);
				} else if (type == "float") {
					ok = vm->DispatchMethodCall(obj, "SetModSettingFloat", RE::MakeFunctionArguments(RE::BSFixedString(id), it["value"].get<float>()), none);
				} else if (type == "string") {
					ok = vm->DispatchMethodCall(obj, "SetModSettingString", RE::MakeFunctionArguments(RE::BSFixedString(id), RE::BSFixedString(it["value"].get<std::string>())), none);
				}
				sent += ok ? 1 : 0;
			}
			for (const auto& id : a_untick) {  // put the switches back to unticked
				vm->DispatchMethodCall(obj, "SetModSettingBool", RE::MakeFunctionArguments(RE::BSFixedString(id), false), none);
			}
			if (a_items.empty()) {
				SKSE::log::info("[reset] {}: switch was ticked at game start, put back to unticked (nothing reset)", a_name);
				return true;
			}
			if (a_quiet) {
				SKSE::log::info("[install] {}: {} of {} settings applied", a_name, sent, a_items.size());
				return true;
			}
			SKSE::log::info("[reset] {}: {} of {} settings set to their defaults", a_name, sent, a_items.size());
			RE::SendHUDMessage::ShowHUDMessage(std::format("DICK: {} reset to defaults. Reopen the DICK menu to see the new values.", a_name).c_str());
			return true;
		}
	}

	// The FOMOD installer writes Data/SKSE/Plugins/DICK/install-defaults.json: the choices made in the installer (for example which survival
	// columns to show) as MCM settings, plus a stamp. An existing settings file keeps its old values, so DICK sets them through MCM Helper
	// (as the reset switches do), checks on the next settings read that they really are in place, and only then records the stamp in
	// Data/SKSE/Plugins/DICK/cache/install-stamp.txt so this happens on the first install only: later installs and updates, and changes made by hand, are left alone.
	void CheckInstallDefaults(const dick::Ini& a_settings)
	{
		constexpr auto kStampFile = "Data/SKSE/Plugins/DICK/cache/install-stamp.txt";
		static std::atomic_bool s_pending{ false };
		static std::atomic_int  s_attempts{ 0 };
		try {
			bool       ok = false;
			const auto text = dick::ReadFile("Data/SKSE/Plugins/DICK/install-defaults.json", &ok);
			if (!ok) {
				return;
			}
			auto doc = nlohmann::json::parse(text, nullptr, false);
			if (doc.is_discarded() || !doc.contains("stamp") || !doc.contains("items") || !doc["items"].is_array()) {
				return;
			}
			const int stamp = doc["stamp"].get<int>();
			bool      stampOk = false;
			const auto saved = dick::ReadFile(kStampFile, &stampOk);
			if (stampOk) {
				return;  // beta 43: the installer's choices apply on a first install only; an update or reinstall leaves every setting as it is (delete the stamp file to apply them again)
			}
			// Are the wanted values already what the settings say (a fresh install, or the apply below has taken effect)?
			bool match = true;
			for (const auto& it : doc["items"]) {
				const std::string id = it.value("id", "");
				const auto        colon = id.find(':');
				if (colon == std::string::npos || !it.contains("value")) {
					continue;
				}
				const int wanted = it["value"].is_boolean() ? (it["value"].get<bool>() ? 1 : 0) : it["value"].get<int>();
				if (a_settings.GetInt(id.substr(colon + 1) + "/" + id.substr(0, colon), -9999) != wanted) {
					match = false;
				}
			}
			if (match) {
				std::error_code ec;
				std::filesystem::create_directories(std::filesystem::path(kStampFile).parent_path(), ec);
				std::ofstream(kStampFile) << stamp;
				SKSE::log::info("[install] installer choices are in place");
				return;
			}
			if (s_attempts.load() >= 3 || s_pending.exchange(true)) {
				return;
			}
			nlohmann::json items = doc["items"];
			if (const auto tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask([items]() {
					try {
						if (ApplyItems("installer choices", items, {}, true)) {
							s_attempts++;
						}
					} catch (...) {
					}
					s_pending = false;  // the next settings read checks the result
				});
			} else {
				s_pending = false;
			}
		} catch (...) {
		}
	}

	void CheckResetSwitches(const dick::Ini& a_settings)
	{
		try {
			bool       ok = false;
			const auto text = dick::ReadFile(kManifest, &ok);
			if (!ok) {
				return;
			}
			const auto doc = nlohmann::json::parse(text, nullptr, false);
			if (doc.is_discarded()) {
				return;
			}
			struct Fired { std::string name; std::vector<std::string> untick; };
			std::vector<Fired> fired;
			{
				std::lock_guard l(g_lock);
				// Ticking arms the switch (nothing happens yet); unticking while armed cancels. TickReset runs it once the menus are closed.
				// A switch found ticked at game start is just put back to unticked, without resetting anything.
				auto check = [&](const std::string& a_name, const nlohmann::json& a_entry) {
					const std::string key = a_entry.value("trigger", "");
					if (key.empty()) {
						return;
					}
					auto&             st = g_switches[key];
					const bool        on = a_settings.GetInt(key, 0) != 0;
					const auto        slash = key.find('/');
					const std::string id = (slash == std::string::npos ? key : key.substr(slash + 1)) + ":Reset";
					if (!st.seen) {
						st.seen = true;
						st.busy = on;
						if (on) {
							fired.push_back({ a_name, { id } });
						}
					} else if (st.armed) {
						if (!on) {
							st.armed = false;
							SKSE::log::info("[reset] {}: unticked before the menu was closed, cancelled", a_name);
						}
					} else if (on && !st.busy) {
						st.armed = true;
						st.name = a_name;
						st.id = id;
						st.items = a_entry.value("items", nlohmann::json::array());
						SKSE::log::info("[reset] {}: ticked, will reset when the menu is closed (untick to cancel)", a_name);
					} else if (!on) {
						st.busy = false;
					}
				};
				if (doc.contains("all")) {
					check("all DICK settings", doc["all"]);
				}
				for (const auto& p : doc.value("pages", nlohmann::json::array())) {
					check("page '" + p.value("name", "") + "'", p);
				}
			}
			if (fired.empty()) {
				return;
			}
			if (const auto tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask([fired]() {  // Papyrus calls from the game thread
					try {
						for (const auto& f : fired) {
							ApplyItems(f.name, nlohmann::json::array(), f.untick);
						}
					} catch (...) {
						SKSE::log::error("[reset] failed");
					}
				});
			}
		} catch (...) {
		}
	}

	// Called every poll (750 ms). An armed switch fires once the Journal/MCM menu is closed.
	void TickReset()
	{
		try {
			bool any = false;
			{
				std::lock_guard l(g_lock);
				for (const auto& [k, s] : g_switches) {
					any = any || s.armed;
				}
			}
			const auto tasks = any ? SKSE::GetTaskInterface() : nullptr;
			if (!tasks) {
				return;
			}
			tasks->AddTask([]() {
				try {
					const auto ui = RE::UI::GetSingleton();
					if (!ui || ui->IsMenuOpen("Journal Menu") || ui->IsMenuOpen("Mod Configuration Menu")) {
						return;
					}
					struct Job { std::string name, id; nlohmann::json items; };
					std::vector<Job> jobs;
					{
						std::lock_guard l(g_lock);
						for (auto& [k, s] : g_switches) {
							if (s.armed) {
								s.armed = false;
								s.busy = true;
								jobs.push_back({ s.name, s.id, s.items });
							}
						}
					}
					for (const auto& j : jobs) {
						ApplyItems(j.name, j.items, { j.id });
					}
				} catch (...) {
					SKSE::log::error("[reset] failed");
				}
			});
		} catch (...) {
		}
	}
}
