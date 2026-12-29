#pragma once
// Settings of the Active Effects module (formerly DAEDRA.ini), read from the MCM Helper ini [Effects] section.
// Pure C++ so the defaults and the reload edge trigger can be unit-tested outside the game.
#include "dick/SortRender.h"

namespace dick
{
	// Defaults must stay equal to the shipped DAEDRA.ini: logLevel info, logMatches off, dump off, strict off,
	// applyToMenu on, iconMimicType on, both hotkeys off.
	struct EffectSettings
	{
		int  logLevel = 2;  // 0 trace, 1 debug, 2 info, 3 warn, 4 error
		bool logMatches = false;
		bool dumpActiveEffects = false;
		bool strict = false;
		int  effectIconMode = 0;      // Active Effects icons: 0 source icons (rules), 1 effect icons (the icon pack's), 2 off (SkyUI default)
		bool applyToMenu = true;      // mode 0: rows are relabelled by the rules
		bool effectTypeIcons = true;  // modes 0 and 1: the icon pack's effect-type icon rules stay installed
		bool iconMimicType = true;
		bool performanceMode = false;  // 1.0.1: on = item lists are read only when they changed (dick::ListGate); off (default) = as in 1.0.0
		bool enchantIcons = false;   // Enchanting Table, Enchantment tab: DICK puts an icon label on each enchantment
		int  dumpKey = 0;    // DirectInput scan code, <= 0 = off (MCM Helper keymap stores -1 for "none")
		int  reloadKey = 0;  // same
		int  reloadCounter = 0;  // the "reload rules now" toggle; only a CHANGE of this value means anything

		static EffectSettings From(const Ini& a_ini)
		{
			EffectSettings s;
			const auto     b = [&](const char* k, bool d) { return a_ini.GetInt(k, d ? 1 : 0) != 0; };
			s.logLevel = a_ini.GetInt("Effects/uLogLevel", s.logLevel);
			if (s.logLevel < 0 || s.logLevel > 4) {
				s.logLevel = 2;
			}
			s.logMatches = b("Effects/bLogMatches", s.logMatches);
			s.dumpActiveEffects = b("Effects/bDumpOnOpen", s.dumpActiveEffects);
			s.strict = b("Effects/bStrict", s.strict);
			// 0.12.0: one switch (on / off) and a choice (source icons / effect icons); the mode numbers below stay as they were
			const int type = std::clamp(a_ini.GetInt("Effects/iActiveEffectIconType", 0), 0, 1);
			s.effectIconMode = b("Effects/bActiveEffectIcons", true) ? type : 2;
			s.enchantIcons = b("Effects/bEnchantIcons", false);
			s.performanceMode = b("Effects/bPerformanceMode", false);
			s.applyToMenu = s.effectIconMode == 0;
			s.effectTypeIcons = s.effectIconMode != 2;
			s.iconMimicType = b("Effects/bCopyType", s.iconMimicType);
			s.dumpKey = a_ini.GetInt("Effects/iDumpKey", s.dumpKey);
			s.reloadKey = a_ini.GetInt("Effects/iReloadKey", s.reloadKey);
			s.reloadCounter = a_ini.GetInt("Effects/bReloadNow", s.reloadCounter);
			return s;
		}
	};

	// Edge trigger: the first value seen is the baseline (no reload at startup), every later change fires once.
	struct ReloadTrigger
	{
		bool seen = false;
		int  last = 0;

		bool Update(int a_value)
		{
			if (!seen) {
				seen = true;
				last = a_value;
				return false;
			}
			const bool fired = a_value != last;
			last = a_value;
			return fired;
		}
	};
}
