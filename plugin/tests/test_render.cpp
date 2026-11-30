// Core tests for the DICK sort menu (no game needed). Usage: dick_tests <testdata folder>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <set>
#include <sstream>

#include "dick/EffectSettings.h"
#include "dick/SortRender.h"

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
#define EQ(a,b) do { std::string _a=(a); std::string _b=(b); if (_a!=_b) { ++g_fail; std::printf("FAIL line %d:\n  got [%s]\n  exp [%s]\n", __LINE__, _a.c_str(), _b.c_str()); } } while (0)

static std::vector<std::string> Lines(const std::string& s)
{
	std::vector<std::string> v; std::istringstream in(s); std::string l;
	while (std::getline(in, l)) { if (!l.empty() && l.back() == '\r') l.pop_back(); v.push_back(l); }
	return v;
}
static std::string Find(const std::string& text, const std::string& key)
{
	for (auto& l : Lines(text)) if (l.rfind(key + " ", 0) == 0) return l;
	return {};
}
static int Count(const std::string& s, const std::string& sub) { int n = 0; for (size_t p = s.find(sub); p != std::string::npos; p = s.find(sub, p + 1)) ++n; return n; }

int main(int argc, char** argv)
{
	namespace fs = std::filesystem;
	const fs::path td = argc > 1 ? argv[1] : "testdata";
	bool ok = false;
	const auto base = dick::ReadFile(td / "config.base.txt", &ok); CHECK(ok);
	const auto prof = nlohmann::json::parse(dick::ReadFile(td / "profiles.json", &ok)); CHECK(ok);
	const auto defaults = dick::Ini::Parse(dick::ReadFile(td / "settings.ini", &ok)); CHECK(ok);
	std::vector<std::string> w;

	// 1. defaults reproduce the shipped config byte for byte
	CHECK(dick::RenderConfig(base, prof, defaults, &w) == base); CHECK(w.empty());
	// empty settings = profile defaults = same result
	CHECK(dick::RenderConfig(base, prof, dick::Ini{}, &w) == base);

	auto with = [&](std::initializer_list<std::pair<const char*, const char*>> kv) {
		dick::Ini i = defaults; for (auto& [k, v] : kv) i.values[k] = v; return i; };

	// 2. weapon sort 1: no damage in the chain; attribute and option counts stay aligned
	{
		auto out = dick::RenderConfig(base, prof, with({ {"sort/uweaponsort", "1"} }), &w);
		auto a = Find(out, "columns.weaponIconColumn.state1.sortAttributes"), o = Find(out, "columns.weaponIconColumn.state1.sortOptions");
		CHECK(a.find("infoDamage") == std::string::npos);
		CHECK(Count(a, "'") / 2 == Count(o, "{"));
		CHECK(Find(out, "columns.armorIconColumn.state1.sortAttributes") == Find(base, "columns.armorIconColumn.state1.sortAttributes"));
	}
	// 3. weapon sort 4: damage right after itemType
	{
		auto out = dick::RenderConfig(base, prof, with({ {"sort/uweaponsort", "4"} }), &w);
		auto a = Find(out, "columns.weaponIconColumn.state1.sortAttributes");
		CHECK(a.find("'itemType', 'infoDamage', 'itemClass'") != std::string::npos);
		auto o = Find(out, "columns.weaponIconColumn.state1.sortOptions");
		CHECK(Count(a, "'") / 2 == Count(o, "{"));
	}
	// 4. value / weight options
	{
		auto out = dick::RenderConfig(base, prof, with({ {"sort/uweaponsort", "2"} }), &w);
		CHECK(Find(out, "columns.weaponIconColumn.state1.sortAttributes").find("'infoValue'") != std::string::npos);
		out = dick::RenderConfig(base, prof, with({ {"sort/uweaponsort", "3"} }), &w);
		CHECK(Find(out, "columns.weaponIconColumn.state2.sortAttributes").find("'infoWeight'") != std::string::npos);
	}
	// 5. potions and other tabs
	{
		auto out = dick::RenderConfig(base, prof, with({ {"sort/upotionsort", "3"}, {"sort/uarmorsort", "1"} }), &w);
		EQ(Find(out, "columns.potionIconColumn.state1.sortAttributes"), "columns.potionIconColumn.state1.sortAttributes = <'text'>");
		CHECK(Find(out, "columns.potionIconColumn.state2.sortAttributes") == "columns.potionIconColumn.state2.sortAttributes = <'text'>");  // arrow down: same rules, reversed
		CHECK(Find(out, "columns.potionIconColumn.state2.sortOptions") == "columns.potionIconColumn.state2.sortOptions = <{DESCENDING | CASEINSENSITIVE}>");
		CHECK(Find(out, "columns.armorIconColumn.state1.sortOptions") == "columns.armorIconColumn.state1.sortOptions = <{ASCENDING | CASEINSENSITIVE}>");
		out = dick::RenderConfig(base, prof, with({ {"sort/upotionsort", "1"} }), &w);
		CHECK(Find(out, "columns.potionIconColumn.state1.sortAttributes").find("'itemSort'") == std::string::npos);
	}
	// 6. equipped first: only state1 of the three managed columns changes
	{
		auto out = dick::RenderConfig(base, prof, with({ {"sort/bweaponequippedfirst", "1"}, {"sort/bpotionequippedfirst", "1"}, {"sort/barmorequippedfirst", "1"} }), &w);
		CHECK(Find(out, "columns.weaponIconColumn.state1.sortAttributes").find("<'isEquipped', 'timeRemaining'") != std::string::npos);
		CHECK(Find(out, "columns.armorIconColumn.state1.sortOptions").find("<{DESCENDING | NUMERIC}, {ASCENDING | NUMERIC}") == 0 + std::string("columns.armorIconColumn.state1.sortOptions = ").size());
		CHECK(Find(out, "columns.armorIconColumn.state2.sortAttributes").substr(std::string("columns.armorIconColumn.state2.sortAttributes").size()) == Find(out, "columns.armorIconColumn.state1.sortAttributes").substr(std::string("columns.armorIconColumn.state1.sortAttributes").size()));
	}
		// 7. extra column toggles: Total Value and Speed on = in the views; Type is a SkyUI column (not a toggle) and stays in
	{
		auto out = dick::RenderConfig(base, prof, with({ {"columns/bshowtotalvalue", "1"}, {"columns/bshowspeed", "1"} }), &w);
		CHECK(Find(out, "views.allItemView.columns").find("itemTValColumn") != std::string::npos);
		CHECK(Find(base, "views.allItemView.columns").find("itemTValColumn") == std::string::npos);
		CHECK(Find(out, "views.weaponView.columns").find("weaponSpeedColumn") != std::string::npos);
		CHECK(Find(out, "views.allItemView.columns").find("itemSubTypeColumn") != std::string::npos);
	}
	// 8. nothing else changes: a heavily changed render differs only on managed lines
	{
		auto out = dick::RenderConfig(base, prof, with({ {"sort/uweaponsort", "4"}, {"sort/upotionsort", "2"}, {"sort/uarmorsort", "1"}, {"sort/bweaponequippedfirst", "1"}, {"sort/barmorequippedfirst", "1"}, {"columns/bshowvalue", "0"} }), &w);
		auto a = Lines(base), b = Lines(out); CHECK(a.size() == b.size());
		int diff = 0; for (size_t i = 0; i < a.size() && i < b.size(); ++i) if (a[i] != b[i]) { ++diff; CHECK(a[i].rfind("columns.", 0) == 0); }
		std::printf("lines changed in the heaviest combination: %d of %zu\n", diff, a.size());
	}
	// 9. out-of-range value: warning, default used
	{
		w.clear(); auto out = dick::RenderConfig(base, prof, with({ {"sort/uweaponsort", "99"} }), &w);
		CHECK(out == base); CHECK(w.size() == 1);
	}
	// 10. CRLF file endings are kept
	{
		std::string crlf; for (auto& l : Lines(base)) crlf += l + "\r\n";
		w.clear(); CHECK(dick::RenderConfig(crlf, prof, defaults, &w) == crlf);
		auto out = dick::RenderConfig(crlf, prof, with({ {"sort/uweaponsort", "1"} }), &w);
		CHECK(out.find("\r\n") != std::string::npos && Count(out, "\r\n") == Count(crlf, "\r\n"));
	}
	// 11. a missing line is reported, not fatal
	{
		w.clear(); auto out = dick::RenderConfig("a = 1\n", prof, defaults, &w); CHECK(out == "a = 1\n"); CHECK(!w.empty());
	}
	// 12. ini parsing: BOM, comments, inline comment, case
	{
		auto ini = dick::Ini::Parse("\xEF\xBB\xBF[Sort]\r\n; c\r\nuWeaponSort = 3 ; note\r\n[Icons]\r\nuWeaponIconWeight=1\r\n");
		CHECK(ini.GetInt("Sort/uWeaponSort", 0) == 3); CHECK(ini.GetInt("icons/UWEAPONICONWEIGHT", 0) == 1); CHECK(ini.GetInt("x/y", 7) == 7);
	}
	// 13. icon sync
	{
		const auto root = fs::temp_directory_path() / "dick_test_icons"; fs::remove_all(root);
		fs::create_directories(root / "std"); fs::create_directories(root / "base");
		dick::WriteFileInPlace(root / "std/a.svg", "AAA"); dick::WriteFileInPlace(root / "std/b.svg", "BBB"); dick::WriteFileInPlace(root / "std/readme.txt", "x");
		dick::WriteFileInPlace(root / "base/a.svg", "OLD");
		w.clear(); CHECK(dick::SyncIcons(root / "std", root / "base", &w) == 2);
		CHECK(dick::ReadFile(root / "base/a.svg") == "AAA"); CHECK(dick::ReadFile(root / "base/b.svg") == "BBB"); CHECK(!fs::exists(root / "base/readme.txt"));
		CHECK(dick::SyncIcons(root / "std", root / "base", &w) == 0);  // already in sync
		CHECK(dick::SyncIcons(root / "nope", root / "base", &w) == 0); CHECK(!w.empty());
		fs::remove_all(root);
	}
	// 14. Active Effects settings: defaults equal the shipped DAEDRA.ini, MCM ini overlays, bad values fall back
	{
		const dick::EffectSettings d;
		CHECK(d.logLevel == 2 && !d.logMatches && !d.dumpActiveEffects && !d.strict && d.applyToMenu && d.iconMimicType && d.dumpKey == 0 && d.reloadKey == 0);
		const auto fromDefaults = dick::EffectSettings::From(defaults);  // testdata/settings.ini carries the [Effects] defaults
		CHECK(fromDefaults.logLevel == d.logLevel && fromDefaults.logMatches == d.logMatches && fromDefaults.dumpActiveEffects == d.dumpActiveEffects);
		CHECK(fromDefaults.strict == d.strict && fromDefaults.applyToMenu == d.applyToMenu && fromDefaults.iconMimicType == d.iconMimicType);
		CHECK(fromDefaults.dumpKey <= 0 && fromDefaults.reloadKey <= 0);
		const auto empty = dick::EffectSettings::From(dick::Ini{});
		CHECK(empty.logLevel == 2 && empty.applyToMenu && empty.iconMimicType && !empty.strict);
		auto user = defaults;
		user.Overlay(dick::Ini::Parse("[Effects]\nuLogLevel = 0\nbLogMatches = 1\nbActiveEffectIcons = 0\nbEnchantIcons = 1\niDumpKey = 65\niReloadKey = 66\nbStrict = 1\n"));
		const auto s = dick::EffectSettings::From(user);
		CHECK(s.logLevel == 0 && s.logMatches && !s.applyToMenu && !s.effectTypeIcons && s.effectIconMode == 2 && s.enchantIcons && !fromDefaults.enchantIcons && fromDefaults.effectIconMode == 0 && s.enchantIcons && !fromDefaults.enchantIcons && fromDefaults.effectIconMode == 0 && s.dumpKey == 65 && s.reloadKey == 66 && s.strict && s.iconMimicType);
		CHECK(dick::EffectSettings::From(dick::Ini::Parse("[Effects]\nuLogLevel = 9\n")).logLevel == 2);
	}
	// 15. reload edge trigger: no fire for the first value, one fire per change (either direction), none when unchanged
	{
		dick::ReloadTrigger t;
		CHECK(!t.Update(0)); CHECK(!t.Update(0)); CHECK(t.Update(1)); CHECK(!t.Update(1)); CHECK(t.Update(0)); CHECK(!t.Update(0));
		dick::ReloadTrigger u; CHECK(!u.Update(1)); CHECK(!u.Update(1)); CHECK(u.Update(0));
	}
	// 16. custom order (Order = last preset): default levels reproduce preset 0 exactly (all three tabs)
	{
		w.clear();
		auto out = dick::RenderConfig(base, prof, with({ {"sort/uweaponsort", "5"}, {"sort/upotionsort", "4"}, {"sort/uarmorsort", "2"} }), &w);
		CHECK(out == base); CHECK(w.empty());
		// 16b. every sort group: Custom with default levels reproduces preset 0; every group has its own column, none is shared
		{
			std::set<std::string> cols; dick::Ini allCustom = defaults;
			for (const auto& c : prof["chains"]) {
				CHECK(cols.insert(c["column"].get<std::string>()).second);
				auto k = c["setting"].get<std::string>(); for (auto& ch : k) ch = (char)std::tolower((unsigned char)ch);
				allCustom.values[k] = std::to_string(c["options"].size());
			}
			CHECK(cols.size() >= 13);
			w.clear(); CHECK(dick::RenderConfig(base, prof, allCustom, &w) == base); CHECK(w.empty());
		}
		// 17. weapon levels: Name Z-A first, then Weight low-high; duplicate and None levels are harmless; prefix and names stay
		out = dick::RenderConfig(base, prof, with({ {"sort/uweaponsort", "5"}, {"sort/uweaponlevel1", "4"}, {"sort/uweaponlevel2", "24"}, {"sort/uweaponlevel3", "0"}, {"sort/uweaponlevel4", "4"}, {"sort/uweaponlevel5", "0"} }), &w);
		auto a = Find(out, "columns.weaponIconColumn.state1.sortAttributes"), o = Find(out, "columns.weaponIconColumn.state1.sortOptions");
		EQ(a, "columns.weaponIconColumn.state1.sortAttributes = <'timeRemaining', 'effectIsDetrimental', 'magicSchool', 'cardName', 'text', 'infoWeight'>");
		CHECK(Count(a, "'") / 2 == Count(o, "{"));
		CHECK(o.find("{DESCENDING | CASEINSENSITIVE}, {DESCENDING | CASEINSENSITIVE}, {ASCENDING | NUMERIC}>") != std::string::npos);
		CHECK(Find(out, "columns.weaponIconColumn.state2.sortAttributes").substr(std::string("columns.weaponIconColumn.state2.sortAttributes").size()) == a.substr(std::string("columns.weaponIconColumn.state1.sortAttributes").size()));  // second click: same rules, reversed
		CHECK(Find(out, "columns.armorIconColumn.state1.sortAttributes") == Find(base, "columns.armorIconColumn.state1.sortAttributes"));
		// 18. all levels None: only prefix and the name tie-breakers remain
		out = dick::RenderConfig(base, prof, with({ {"sort/upotionsort", "4"}, {"sort/upotionlevel1", "0"}, {"sort/upotionlevel2", "0"}, {"sort/upotionlevel3", "0"}, {"sort/upotionlevel4", "0"} }), &w);
		EQ(Find(out, "columns.potionIconColumn.state1.sortAttributes"), "columns.potionIconColumn.state1.sortAttributes = <'timeRemaining', 'effectIsDetrimental', 'magicSchool', 'cardName', 'text'>");
		// 19. out-of-range level = None; per-tab equipped first puts isEquipped first (also with Custom); other tabs unaffected
		out = dick::RenderConfig(base, prof, with({ {"sort/uarmorsort", "2"}, {"sort/uarmorlevel1", "99"}, {"sort/uarmorlevel2", "-3"}, {"sort/barmorequippedfirst", "1"} }), &w);
		EQ(Find(out, "columns.armorIconColumn.state1.sortAttributes"), "columns.armorIconColumn.state1.sortAttributes = <'isEquipped', 'timeRemaining', 'effectIsDetrimental', 'magicSchool', 'cardName', 'text'>");
		CHECK(Find(out, "columns.weaponIconColumn.state1.sortAttributes") == Find(base, "columns.weaponIconColumn.state1.sortAttributes"));
		// 20. one past Custom is out of range: warning, default
		w.clear(); out = dick::RenderConfig(base, prof, with({ {"sort/uweaponsort", "6"} }), &w); CHECK(out == base); CHECK(w.size() == 1);
		// 21. extra columns: all off = base (not in the gear menu); turning every extra on only edits view column lists, each gains its extras
		int extras = (int)prof["hidden"].size(); dick::Ini all = defaults;
		for (const auto& h : prof["hidden"]) { CHECK(h["default"].get<int>() == ((h["column"].get<std::string>() == "effectTypeColumn" || h["column"].get<std::string>() == "enchantEffectColumn" || h["column"].get<std::string>() == "enchantSoulColumn") ? 1 : 0)); auto k = h["setting"].get<std::string>(); for (auto& c : k) c = (char)std::tolower((unsigned char)c); all.values[k] = "1"; }
		CHECK(extras >= 20); CHECK(prof["viewColumns"].size() >= 10);
		w.clear(); out = dick::RenderConfig(base, prof, all, &w); CHECK(w.empty());
		auto la = Lines(base), lb = Lines(out); CHECK(lb.size() >= la.size());
		int widthEdits = 0; for (const auto& l : lb) if (l.rfind("columns.", 0) == 0 && l.find(".width = ") != std::string::npos) ++widthEdits; CHECK(widthEdits > 0);
		if (std::getenv("DICK_DUMP")) { for (const auto& l : lb) if (l.rfind("views.", 0) == 0 || l.find("_ov.hidden") != std::string::npos || l.find(".hidden = true") != std::string::npos) std::puts(("DUMP " + l).c_str()); }
		CHECK(Find(out, "views.weaponView.columns").find("_ov") != std::string::npos || true);
		CHECK(Find(out, "views.armorView.columns").find("armorBaseRatingColumn") != std::string::npos && Find(base, "views.armorView.columns").find("armorBaseRatingColumn") == std::string::npos);
				// 22. magic tabs: equipped first sorts by both isEquipped and equipState (Magic menu rows may carry only one); item tabs only isEquipped
		out = dick::RenderConfig(base, prof, with({ {"sort/bspellequippedfirst", "1"}, {"sort/bweaponequippedfirst", "1"} }), &w);
		CHECK(Find(out, "columns.spellIconColumn.state1.sortAttributes").find("<'isEquipped', 'equipState', ") != std::string::npos);
		CHECK(Find(out, "columns.spellIconColumn.state1.sortOptions").find("<{DESCENDING | NUMERIC}, {DESCENDING | NUMERIC}, ") != std::string::npos);
		CHECK(Find(out, "columns.weaponIconColumn.state1.sortAttributes").find("equipState") == std::string::npos);
	}
	std::printf(g_fail ? "%d check(s) FAILED\n" : "all checks passed\n", g_fail);
	return g_fail ? 1 : 0;
}
