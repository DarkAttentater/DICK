#include "Effects.h"

namespace dick::fx::plugin
{
	namespace
	{
		class MenuSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				try {
					if (a_event && a_event->opening && a_event->menuName == RE::MagicMenu::MENU_NAME && GetConfig().dumpActiveEffects) {
						DumpActiveEffects("Magic menu opened");
					}
					if (a_event && a_event->opening && a_event->menuName == RE::MagicMenu::MENU_NAME) {
						RequestRowReport();
						ScheduleLearnSpellLabels(240);
						ScheduleApply(240);
						SKSE::log::info("[effects] Magic menu opened: Active Effects icons are {}{}", IconModeName(GetConfig().effectIconMode), GetConfig().applyToMenu ? "" : ", rows left as SkyUI shows them");
					}
					if (a_event && a_event->opening && (a_event->menuName == RE::InventoryMenu::MENU_NAME || a_event->menuName == RE::ContainerMenu::MENU_NAME ||
														a_event->menuName == RE::BarterMenu::MENU_NAME || a_event->menuName == RE::GiftMenu::MENU_NAME || a_event->menuName == RE::CraftingMenu::MENU_NAME)) {
						if (a_event->menuName != RE::CraftingMenu::MENU_NAME) {
							RequestListRefresh();  // crafting menus always walk; they get no extra passes
						}
						ScheduleTotals(240);
					}
					if (a_event && a_event->opening && a_event->menuName == RE::InventoryMenu::MENU_NAME) {
						SKSE::log::info("[effects] Inventory menu opened: reading item icon labels");
						ScheduleLearnLabels(240);
					}
				} catch (...) {
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		class InputSink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				try {
					const auto& cfg = GetConfig();
					if (!a_event) {  // not skipped when both hotkeys are off: tab switches still need the re-apply below
						return RE::BSEventNotifyControl::kContinue;
					}
					if (RE::UI::GetSingleton() && RE::UI::GetSingleton()->IsMenuOpen(RE::MagicMenu::MENU_NAME)) {
						ScheduleLearnSpellLabels(2);
						ScheduleApply(2);  // tab switches and filters rebuild the list after input
					}
					if (const auto ui = RE::UI::GetSingleton(); ui && (ui->IsMenuOpen(RE::InventoryMenu::MENU_NAME) || ui->IsMenuOpen(RE::ContainerMenu::MENU_NAME) ||
																		   ui->IsMenuOpen(RE::BarterMenu::MENU_NAME) || ui->IsMenuOpen(RE::GiftMenu::MENU_NAME) || ui->IsMenuOpen(RE::CraftingMenu::MENU_NAME))) {
						ScheduleTotals(2);  // cheap unless the list changed (dick::ListGate); crafting always walks
					}
					if (cfg.applyToMenu && RE::UI::GetSingleton() && RE::UI::GetSingleton()->IsMenuOpen(RE::InventoryMenu::MENU_NAME)) {
						ScheduleLearnLabels(2);  // rows get their labels as tabs are viewed
					}
					for (auto* e = *a_event; e; e = e->next) {
						const auto button = e->AsButtonEvent();
						if (!button || !button->IsDown() || button->GetDevice() != RE::INPUT_DEVICE::kKeyboard) {
							continue;
						}
						const auto code = button->GetIDCode();
						const std::uint32_t reloadKey = cfg.reloadKey.load();
						const std::uint32_t dumpKey = cfg.dumpKey.load();
						if (reloadKey && code == reloadKey) {
							ReloadRules();
							RE::SendHUDMessage::ShowHUDMessage(std::format("DICK {}: rules reloaded ({} loaded)", DICK_VERSION_STR, GetEngine().RuleCount()).c_str());
						} else if (dumpKey && code == dumpKey) {
							DumpActiveEffects("hotkey");
							DumpMenuStructure();
							RE::SendHUDMessage::ShowHUDMessage(std::format("DICK {}: dump written to DICK.log", DICK_VERSION_STR).c_str());
						}
					}
				} catch (...) {
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// 1.0.1: dropping, storing, taking, buying or selling part of a stack rebuilds rows after the last input; this says when.
		class MoveSink final : public RE::BSTEventSink<RE::TESContainerChangedEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESContainerChangedEvent* a_event, RE::BSTEventSource<RE::TESContainerChangedEvent>*) override
			{
				try {
					if (a_event) {
						OnItemsMoved();
					}
				} catch (...) {
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		MoveSink  g_moveSink;
		MenuSink  g_menuSink;
		InputSink g_inputSink;
	}

	void InstallSinks()
	{
		if (const auto ui = RE::UI::GetSingleton()) {
			ui->AddEventSink<RE::MenuOpenCloseEvent>(&g_menuSink);
		} else {
			SKSE::log::warn("[effects] UI singleton unavailable, Magic menu events are disabled");
		}
		if (const auto events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESContainerChangedEvent>(&g_moveSink);
		} else {
			SKSE::log::warn("[effects] script events unavailable, the list is not re-read when items move");
		}
		if (const auto input = RE::BSInputDeviceManager::GetSingleton()) {
			input->AddEventSink(&g_inputSink);
		} else {
			SKSE::log::warn("[effects] Input manager unavailable, hotkeys are disabled");
		}
		if (GetConfig().applyToMenu) {
			SKSE::log::info("[effects] applyToMenu is on: Active Effects rows will be relabelled by matching rules");
		}
	}
}
