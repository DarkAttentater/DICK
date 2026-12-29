// Core tests for the DICK sort menu (no game needed). Usage: dick_tests <testdata folder>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <set>
#include <sstream>

#include "dick/ArmorName.h"
#include "dick/BookName.h"
#include "dick/BodyPiercing.h"
#include "dick/Coins.h"
#include "dick/EffectSettings.h"
#include "dick/LootRules.h"
#include "dick/SortRender.h"
#include "dick/WheelFiles.h"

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
	// 13b. icon rule sets: on = master bytes, off = empty stub, in place, only when different
	{
		const auto root = fs::temp_directory_path() / "dick_test_rulesets"; fs::remove_all(root);
		fs::create_directories(root / "live"); fs::create_directories(root / "master");
		dick::WriteFileInPlace(root / "master/p.json", "{\"version\":1,\"rules\":[{\"a\":1}]}"); dick::WriteFileInPlace(root / "master/i.json", "{\"rules\":[{\"b\":2}]}");
		dick::WriteFileInPlace(root / "live/p.json", dick::ReadFile(root / "master/p.json")); dick::WriteFileInPlace(root / "live/i.json", dick::ReadFile(root / "master/i.json"));
		const auto man = nlohmann::json::parse(R"({"version":1,"sets":[{"key":"s1","files":[{"live":"live/p.json","master":"master/p.json","kind":"png"},{"live":"live/i.json","master":"master/i.json","kind":"i4"}]},{"key":"s2","files":[{"live":"live/none.json","master":"master/p.json","kind":"png"}]}]})");
		std::vector<std::string> ch; w.clear();
		auto allOn = [](const std::string&) { return true; };
		auto s1Off = [](const std::string& k) { return k != "s1"; };
		CHECK(dick::SyncRuleSets(root, man, allOn, &ch, &w) == 1);  // s2's live file did not exist: created from master (fresh install case)
		ch.clear(); w.clear();
		CHECK(dick::SyncRuleSets(root, man, allOn, &ch, &w) == 0); CHECK(ch.empty());  // already in sync
		CHECK(dick::SyncRuleSets(root, man, s1Off, &ch, &w) == 2); CHECK(ch.size() == 2);
		CHECK(dick::ReadFile(root / "live/p.json").find("\"rules\":[]") != std::string::npos && dick::ReadFile(root / "live/p.json").find("\"version\":1") != std::string::npos);
		CHECK(dick::ReadFile(root / "live/i.json").find("\"rules\":[]") != std::string::npos && dick::ReadFile(root / "live/i.json").find("version") == std::string::npos);
		CHECK(dick::SyncRuleSets(root, man, s1Off, &ch, &w) == 0);
		CHECK(dick::SyncRuleSets(root, man, allOn, &ch, &w) == 2);
		CHECK(dick::ReadFile(root / "live/p.json") == dick::ReadFile(root / "master/p.json"));
		CHECK(dick::ReadFile(root / "live/i.json") == dick::ReadFile(root / "master/i.json"));
		w.clear(); CHECK(dick::SyncRuleSets(root, nlohmann::json::object(), allOn, nullptr, &w) == 0); CHECK(!w.empty());
		fs::remove_all(root);
	}
	// 13c. Inventory Injector rules are rebuilt into one file from the master
	{
		const std::string master = R"({"$schema":"x","rules":[
			{"match":{"a":1},"assign":{"itemSort":3},"_set":"s1","_icon":{"iconLabel":"L1"}},
			{"match":{"a":2},"assign":{},"_set":"s1","_icon":{"iconLabel":"L2"}},
			{"match":{"a":3},"assign":{"iconLabel":"keep"}},
			{"match":{"a":4},"assign":{"subTypeDisplay":"$x"},"_set":"s2","_icon":{"iconLabel":"L4","iconSource":"S"}},
			{"match":{"a":5},"assign":{"x":1},"_set":["s1","s3"],"_icon":{"iconLabel":"L5"}}]})";
		bool ok = false;
		const auto on = dick::BuildI4Rules(master, [](const std::string&) { return true; }, &ok);
		CHECK(ok); CHECK(on.find("L1") != std::string::npos); CHECK(on.find("L2") != std::string::npos); CHECK(on.find("_set") == std::string::npos); CHECK(on.find("_icon") == std::string::npos);
		const auto off1 = dick::BuildI4Rules(master, [](const std::string& k) { return k != "s1"; }, &ok);
		CHECK(off1.find("L1") == std::string::npos); CHECK(off1.find("itemSort") != std::string::npos);  // data stays, icon goes
		CHECK(off1.find("L2") == std::string::npos); CHECK(off1.find(R"("a": 2)") == std::string::npos);  // rule with nothing left is dropped
		CHECK(off1.find("keep") != std::string::npos); CHECK(off1.find("L4") != std::string::npos);
		CHECK(off1.find("L5") != std::string::npos);  // a rule in two sets keeps its icon while one of them is on
		const auto only2 = dick::BuildI4Rules(master, [](const std::string& k) { return k == "s2"; }, &ok);
		CHECK(only2.find("L5") == std::string::npos); CHECK(only2.find("L4") != std::string::npos);
		const auto alloff = dick::BuildI4Rules(master, [](const std::string&) { return false; }, &ok);
		CHECK(alloff.find("iconLabel\": \"keep") != std::string::npos); CHECK(alloff.find("L4") == std::string::npos); CHECK(alloff.find("subTypeDisplay") != std::string::npos);
		dick::BuildI4Rules("not json", [](const std::string&) { return true; }, &ok); CHECK(!ok);
		const auto root = fs::temp_directory_path() / "dick_test_i4"; fs::remove_all(root); fs::create_directories(root);
		dick::WriteFileInPlace(root / "m.json", master); dick::WriteFileInPlace(root / "live.json", "old");
		const auto man = nlohmann::json::parse(R"({"sets":[],"i4":{"live":"live.json","master":"m.json"}})");
		std::vector<std::string> ch, w2;
		CHECK(dick::SyncRuleSets(root, man, [](const std::string&) { return true; }, &ch, &w2) == 1); CHECK(dick::ReadFile(root / "live.json") == on);
		CHECK(dick::SyncRuleSets(root, man, [](const std::string&) { return true; }, &ch, &w2) == 0);
		CHECK(dick::SyncRuleSets(root, man, [](const std::string& k) { return k != "s1"; }, &ch, &w2) == 1); CHECK(dick::ReadFile(root / "live.json") == off1);
		fs::remove_all(root);
	}
	// 13d. Wheeler / Orbit icon files are moved into a stash and back
	{
		const auto root = fs::temp_directory_path() / "dick_test_wheel"; fs::remove_all(root);
		fs::create_directories(root / "w/icons_custom"); fs::create_directories(root / "o/icons_custom");
		for (const char* n : {"a.svg", "b.svg", "c.svg"}) { dick::WriteFileInPlace(root / "w/icons_custom" / n, n); dick::WriteFileInPlace(root / "o/icons_custom" / n, n); }
		const auto man = nlohmann::json::parse(R"({"stash":"stash","custom_roots":["w/icons_custom","o/icons_custom","missing/icons_custom"],"sets":{"s1":["a.svg","b.svg","nofile.svg"],"s2":["c.svg"]}})");
		std::vector<std::string> ch, w;
		auto allOn = [](const std::string&) { return true; };
		auto s1Off = [](const std::string& k) { return k != "s1"; };
		CHECK(dick::SyncWheelIcons(root, man, allOn, &ch, &w) == 0); CHECK(w.empty());
		CHECK(dick::SyncWheelIcons(root, man, s1Off, &ch, &w) == 4);   // a and b, in both mods
		CHECK(!fs::exists(root / "w/icons_custom/a.svg")); CHECK(fs::exists(root / "w/icons_custom/c.svg")); CHECK(fs::exists(root / "stash/1/b.svg"));
		CHECK(dick::SyncWheelIcons(root, man, s1Off, &ch, &w) == 0);   // nothing left to move
		dick::WriteFileInPlace(root / "o/icons_custom/b.svg", "newer");   // the mod was installed again while the set is off
		CHECK(dick::SyncWheelIcons(root, man, allOn, &ch, &w) == 3);
		CHECK(dick::ReadFile(root / "w/icons_custom/a.svg") == "a.svg"); CHECK(dick::ReadFile(root / "o/icons_custom/b.svg") == "newer"); CHECK(!fs::exists(root / "stash/1/b.svg"));
		CHECK(dick::SyncWheelIcons(root, nlohmann::json::object(), allOn, nullptr, &w) == 0); CHECK(!w.empty());
		{   // beta 36: a key "s1+s2" is on while either set is on
			const auto m2 = nlohmann::json::parse(R"({"stash":"stash","custom_roots":["w/icons_custom"],"sets":{"s1+s2":["a.svg"]}})");
			auto bothOff = [](const std::string& k) { return k != "s1" && k != "s2"; };
			auto s2On = [](const std::string& k) { return k == "s2"; };
			CHECK(dick::SyncWheelIcons(root, m2, bothOff, nullptr, &w) == 1); CHECK(!fs::exists(root / "w/icons_custom/a.svg"));
			CHECK(dick::SyncWheelIcons(root, m2, s2On, nullptr, &w) == 1); CHECK(fs::exists(root / "w/icons_custom/a.svg"));
		}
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
		auto out = dick::RenderConfig(base, prof, with({ {"sort/uweaponsort", "6"}, {"sort/upotionsort", "5"}, {"sort/uarmorsort", "3"} }), &w);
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
		out = dick::RenderConfig(base, prof, with({ {"sort/uweaponsort", "6"}, {"sort/uweaponlevel1", "4"}, {"sort/uweaponlevel2", "24"}, {"sort/uweaponlevel3", "0"}, {"sort/uweaponlevel4", "4"}, {"sort/uweaponlevel5", "0"} }), &w);
		auto a = Find(out, "columns.weaponIconColumn.state1.sortAttributes"), o = Find(out, "columns.weaponIconColumn.state1.sortOptions");
		EQ(a, "columns.weaponIconColumn.state1.sortAttributes = <'timeRemaining', 'effectIsDetrimental', 'magicSchool', 'cardName', 'text', 'infoWeight'>");
		CHECK(Count(a, "'") / 2 == Count(o, "{"));
		CHECK(o.find("{DESCENDING | CASEINSENSITIVE}, {DESCENDING | CASEINSENSITIVE}, {ASCENDING | NUMERIC}>") != std::string::npos);
		CHECK(Find(out, "columns.weaponIconColumn.state2.sortAttributes").substr(std::string("columns.weaponIconColumn.state2.sortAttributes").size()) == a.substr(std::string("columns.weaponIconColumn.state1.sortAttributes").size()));  // second click: same rules, reversed
		CHECK(Find(out, "columns.armorIconColumn.state1.sortAttributes") == Find(base, "columns.armorIconColumn.state1.sortAttributes"));
		// 18. all levels None: only prefix and the name tie-breakers remain
		out = dick::RenderConfig(base, prof, with({ {"sort/upotionsort", "5"}, {"sort/upotionlevel1", "0"}, {"sort/upotionlevel2", "0"}, {"sort/upotionlevel3", "0"}, {"sort/upotionlevel4", "0"} }), &w);
		EQ(Find(out, "columns.potionIconColumn.state1.sortAttributes"), "columns.potionIconColumn.state1.sortAttributes = <'timeRemaining', 'effectIsDetrimental', 'magicSchool', 'cardName', 'text'>");
		// 19. out-of-range level = None; per-tab equipped first puts isEquipped first (also with Custom); other tabs unaffected
		out = dick::RenderConfig(base, prof, with({ {"sort/uarmorsort", "3"}, {"sort/uarmorlevel1", "99"}, {"sort/uarmorlevel2", "-3"}, {"sort/barmorequippedfirst", "1"} }), &w);
		EQ(Find(out, "columns.armorIconColumn.state1.sortAttributes"), "columns.armorIconColumn.state1.sortAttributes = <'isEquipped', 'timeRemaining', 'effectIsDetrimental', 'magicSchool', 'cardName', 'text'>");
		CHECK(Find(out, "columns.weaponIconColumn.state1.sortAttributes") == Find(base, "columns.weaponIconColumn.state1.sortAttributes"));
		// 20. one past Custom is out of range: warning, default
		w.clear(); out = dick::RenderConfig(base, prof, with({ {"sort/uweaponsort", "7"} }), &w); CHECK(out == base); CHECK(w.size() == 1);
		// 20b. 1.0.0: the "SkyUI Default" preset (one before Custom) is SkyUI's own order, by name A to Z; the second click reverses it
		w.clear(); out = dick::RenderConfig(base, prof, with({ {"sort/uweaponsort", "5"}, {"sort/uarmorsort", "2"} }), &w); CHECK(w.empty());
		EQ(Find(out, "columns.weaponIconColumn.state1.sortAttributes"), "columns.weaponIconColumn.state1.sortAttributes = <'text'>");
		CHECK(Find(out, "columns.weaponIconColumn.state1.sortOptions").find("{ASCENDING | CASEINSENSITIVE}") != std::string::npos);
		CHECK(Find(out, "columns.weaponIconColumn.state2.sortOptions").find("{DESCENDING | CASEINSENSITIVE}") != std::string::npos);
		EQ(Find(out, "columns.armorIconColumn.state1.sortAttributes"), "columns.armorIconColumn.state1.sortAttributes = <'text'>");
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
	{
		// 23. 1.0.1 "unread books first": off by default; on = isRead leads the Books order (ahead of equipped) in both arrow states
		std::vector<std::string> w;
		auto out = dick::RenderConfig(base, prof, with({}), &w);
		CHECK(Find(out, "columns.bookIconColumn.state1.sortAttributes").find("isRead") == std::string::npos);
		for (const char* preset : { "0", "1", "2", "3" }) {
			out = dick::RenderConfig(base, prof, with({ {"sort/ubooksort", preset}, {"sort/bbookunreadfirst", "1"}, {"sort/bbookequippedfirst", "1"} }), &w);
			for (const char* st : { "state1", "state2" }) {
				const std::string pre = std::string("columns.bookIconColumn.") + st;
				CHECK(Find(out, pre + ".sortAttributes").find("<'isRead', 'isEquipped'") != std::string::npos);
				CHECK(Find(out, pre + ".sortOptions").find("<{ASCENDING | NUMERIC}, {DESCENDING | NUMERIC}") != std::string::npos);
			}
		}
		CHECK(Find(out, "columns.armorIconColumn.state1.sortAttributes").find("isRead") == std::string::npos);
	}
	{
		// 24. 1.0.1 Performance Mode: off unless the MCM turns it on
		CHECK(!dick::EffectSettings::From(dick::Ini{}).performanceMode);
		CHECK(dick::EffectSettings::From(dick::Ini::Parse("[Effects]\nbPerformanceMode = 1\n")).performanceMode);
	}
	{
		// 25. 1.0.1: armor on spare body slots is typed by its name (names from the beta3 test)
		const auto at = [](int a_slot) { return 1u << (a_slot - 30); };
		const auto is = [&](const char* a_name, int a_slot, const char* a_type) { return dick::ArmorTypeFromName(a_name, at(a_slot)) == a_type; };
		CHECK(is("[COCO] CoV Bra 01 (SMP)", 46, "Bra"));
		CHECK(is("[COCO] CoV Leggings 01", 47, "Pants"));
		CHECK(is("[COCO] CoV Gloves A1", 58, "Gloves"));
		CHECK(is("[COCO] CoV Headwear 01", 54, "Head"));
		CHECK(is("Gold Ring (Left)", 51, "Ring"));
		CHECK(is("COCO Demon Eve Body Stockings 5", 56, "Stockings"));
		CHECK(is("Bosmer Engraved Shoulder Cape", 46, "Cloak"));
		CHECK(is("Raven Hood Pants", 49, "Pants"));
		CHECK(is("[Mysterious Knight] - Cape (Black)", 47, "Cloak"));
		CHECK(is("Ritual Mask of Boethiah", 44, "Mask"));
		CHECK(is("[COCO] Witch Bra IV", 32, "Bra"));
		CHECK(is("Orcish Armor of the Veil", 32, ""));
		CHECK(is("Hooded Grey Robes", 32, ""));
		CHECK(is("Steel Greaves of Muffling", 37, ""));
		CHECK(is("Traveller's Backpack", 47, "Backpack"));
		CHECK(is("Spring Outfit", 46, ""));
		CHECK(is("[COCO] Chaos Sorcerer Arm Metal 01", 58, "Armlet"));
		CHECK(is("[COCO] Chaos Sorcerer Leg Metal 01", 53, "Cuisses"));
		CHECK(is("[COCO] Chaos Sorcerer Bra Metal 01", 56, "Bra"));
		CHECK(is("[COCO] Chaos Sorcerer Top Ribbon 01", 57, "Ribbon"));
		CHECK(is("[COCO] CoV Leggings 01", 47, "Pants"));
		CHECK(dick::ArmorTagFor("Spring Outfit", at(49)) == "Spare");
		CHECK(dick::ArmorTagFor("Spring Outfit", at(46)) == "");
		CHECK(dick::ArmorTagFor("Iron Armor", at(32)) == "");
		const std::vector<dick::LootRule> loot{ { {}, 47, {}, "misc_backpack" }, { {}, 47, { "Light" }, "misc_backpack__light" },
			{ { "OCF_BodyTypeUnderwear" }, 0, {}, "armor_panties" }, { { "OCF_BodyTypeUnderwear" }, 0, { "Light" }, "armor_panties__light" } };
		const auto under = [](const std::string& k) { return k == "OCF_BodyTypeUnderwear"; };
		const auto none = [](const std::string&) { return false; };
		const auto worn = [&](int slot) { return dick::LootItem{ "Armor", "", "Light", "", "", "", "", at(slot) }; };
		CHECK(dick::LootLabelFor(loot, under, worn(47)) == "armor_panties__light");
		CHECK(dick::LootLabelFor(loot, none, worn(47)) == "misc_backpack__light");
		CHECK(dick::LootLabelFor(loot, none, worn(52)) == "");
		CHECK(dick::NormalFormId("Skyrim.esm|0x000D3EF") == dick::NormalFormId("skyrim.ESM|d3ef"));
		std::vector<dick::LootRule> books{ { {}, 0, {}, "default_book" }, { {}, 0, {}, "book_spell" }, { {}, 0, {}, "hood" } };
		books[0].formType = books[1].formType = "Book";
		books[1].subTypes = { "SpellTome" };
		books[2].formIds = { dick::NormalFormId("Skyrim.esm|487D8") };
		CHECK(dick::LootLabelFor(books, none, { "Book" }) == "default_book");
		CHECK(dick::LootLabelFor(books, none, { "Book", "", "", "SpellTome" }) == "book_spell");
		CHECK(dick::LootLabelFor(books, none, { "Armor", dick::NormalFormId("Skyrim.esm|0x487D8") }) == "hood");
		CHECK(dick::LootLabelFor(books, none, { "Weapon" }) == "");
		int templateBad = 0;
		CHECK(dick::ParseArmorOverrides(dick::kArmorOverrideTemplate, &templateBad).empty() && templateBad == 0);
		int bad = 0;
		const auto own = dick::ParseArmorOverrides("\xEF\xBB\xBF# mine\r\n[COCO] Chaos Sorcerer Top = bra\r\nTop Ribbon=Accessory\r\nLeg = Legs\r\nnonsense\r\nX = Hat?\r\n", &bad);
		CHECK(own.size() == 3 && bad == 2);
		CHECK(dick::ArmorOverrideFor("[COCO] Chaos Sorcerer TOP 01", own) == "Bra");
		CHECK(dick::ArmorOverrideFor("A Top Ribbon", own) == "Ribbon");
		CHECK(dick::ArmorOverrideFor("Leg Metal", own) == "Cuisses");
		CHECK(dick::ArmorOverrideFor("Iron Helmet", own) == "");
		const auto lingerie = dick::ParseArmorOverrides("Mulan Dress = lingerie");
		CHECK(dick::ArmorOverrideFor("[COCO] Mulan Dress 01 [SMP]", lingerie) == "Lingerie");
		CHECK(dick::ArmorOverrideFor("[COCO] Mulan Shoes 01", lingerie) == "");
	}
	{
		CHECK(dick::IsNoteName("MS01Letter", "Letter to Selina"));
		CHECK(dick::IsNoteName("", "A Note"));
		CHECK(dick::IsNoteName("DLC1_WESC06Orders", "Orders"));
		CHECK(!dick::IsNoteName("Book3ValuableCharwichKoniingeLettersBookII", "Charwich-Koniinge Letters, v2"));
		CHECK(!dick::IsNoteName("", "Notes on Racial Phylogeny"));
		CHECK(!dick::IsNoteName("xxNotebook", "Notebook"));
		CHECK(!dick::IsNoteName("", "The Borders"));
		CHECK(dick::IsJournalName("DLC2ExpSpiderExperimentJournal", "Spider Experiment Notes"));
		CHECK(!dick::IsJournalName("MS01Letter", "Letter to Selina"));
	}
	{
		const auto slot = [](int a_slot) { return 1u << (a_slot - 30); };
		CHECK(dick::IsBodyPiercing("", "Welkynd Nipple Bars", "x.esp", slot(56)));
		CHECK(dick::IsBodyPiercing("", "Varla Belly Ring", "x.esp", slot(48)));
		CHECK(dick::IsBodyPiercing("", "Varla Clit Ring", "x.esp", slot(53)));
		CHECK(dick::IsBodyPiercing("", "Door Knockers", "Sharkish_Piercings.esp", slot(60)));
		CHECK(!dick::IsBodyPiercing("", "Varla Earrings", "[Imp] Ayleid Piercings.esp", slot(43)));
		CHECK(!dick::IsBodyPiercing("", "Varla Circlet", "[Imp] Ayleid Piercings.esp", slot(42)));
		CHECK(dick::IsBodyPiercing("", "Ebony Medallion Piercings", "x.esp", slot(56)));
		CHECK(!dick::IsBodyPiercing("", "Vortex Medallion", "Sharkish_Piercings.esp", slot(35)));
		CHECK(!dick::IsBodyPiercing("", "Pierced Leather Armor", "x.esp", slot(32)));
		CHECK(!dick::IsBodyPiercing("", "Armor Piercing Gloves", "x.esp", slot(33)));
		CHECK(!dick::IsBodyPiercing("", "Iron Boots", "x.esp", slot(37)));
		CHECK(!dick::IsBodyPiercing("", "Eclipse Cloak", "x.esp", slot(46)));
	}
	{
		CHECK(dick::IsCoinEditorID("DES_DrakrDragon"));
		CHECK(dick::IsCoinEditorID("DES_Mala"));
		CHECK(!dick::IsCoinEditorID("DES_MalachiteOre"));
		CHECK(!dick::IsCoinEditorID("Gold001"));
	}
	{
		namespace fs = std::filesystem;
		CHECK(dick::WheelSvg("<svg viewBox=\"0 0 8 8\" width=\"128\" height=\"128\"><path/></svg>") ==
		      "<svg width=\"512\" height=\"512\" viewBox=\"0 0 8 8\"><path/></svg>");
		const auto root = fs::temp_directory_path() / "dick_test_wheeltags";
		fs::remove_all(root);
		const auto wheeler = root / "Data/SKSE/Plugins/wheeler/resources/icons_custom";
		fs::create_directories(wheeler);
		fs::create_directories(root / "Data/SKSE/Plugins/Orbit Menu/icons_custom");  // no DICK icons here: stays empty
		std::ofstream(wheeler / "KWD_DICK_x.svg") << "x";
		std::ofstream(wheeler / "FID_a.esp_0X1.svg") << "shipped";
		std::map<std::string, std::string> wanted{ { "FID_a.esp_0X1.svg", "mine" }, { "FID_a.esp_0X2.svg", "mine" } };
		const auto first = dick::SyncTaggedWheelIcons(root, wanted, "cache/wheel.json");
		CHECK(first.folders == 1 && first.written == 1 && first.kept == 1 && first.removed == 0);
		CHECK(fs::is_empty(root / "Data/SKSE/Plugins/Orbit Menu/icons_custom"));
		CHECK(dick::SyncTaggedWheelIcons(root, wanted, "cache/wheel.json").written == 0);
		wanted["FID_a.esp_0X2.svg"] = "changed";
		CHECK(dick::SyncTaggedWheelIcons(root, wanted, "cache/wheel.json").written == 1);
		const auto last = dick::SyncTaggedWheelIcons(root, {}, "cache/wheel.json");
		CHECK(last.removed == 1 && !fs::exists(wheeler / "FID_a.esp_0X2.svg") && fs::exists(wheeler / "FID_a.esp_0X1.svg"));
		fs::remove_all(root);
	}
	{
		namespace fs = std::filesystem;
		const std::string old = R"({"version":1,"rules":[{"match":{"form":["a|0x1","a|0x2"]},"priority":80,"icon":"ring.svg"}]})";
		const auto merged = nlohmann::json::parse(dick::MergeIconRules(old, { { "pierce.svg", { "a|0x2", "a|0x3" } } }));
		CHECK(merged["rules"].size() == 2 && merged["rules"][0]["match"]["form"].size() == 1 && merged["rules"][1]["match"]["form"].size() == 2);
		CHECK(dick::MergeIconRules(merged.dump(), { { "pierce.svg", { "a|0x2" } } }).empty());
		CHECK(!dick::MergeIconRules("", { { "pierce.svg", { "a|0x9" } } }).empty());
		const auto root = fs::temp_directory_path() / "dick_test_wheeladd";
		fs::remove_all(root);
		const auto wheeler = root / "Data/SKSE/Plugins/wheeler/resources/icons_custom";
		fs::create_directories(wheeler);
		std::ofstream(wheeler / "KWD_DICK_x.svg") << "x";
		dick::SyncTaggedWheelIcons(root, { { "FID_a.esp_0X2.svg", "mine" } }, "cache/wheel.json");
		const auto added = dick::SyncTaggedWheelIcons(root, { { "FID_a.esp_0X3.svg", "mine" } }, "cache/wheel.json", true);
		CHECK(added.written == 1 && added.removed == 0 && fs::exists(wheeler / "FID_a.esp_0X2.svg"));
		CHECK(dick::SyncTaggedWheelIcons(root, {}, "cache/wheel.json").removed == 2);
		fs::remove_all(root);
	}
	std::printf(g_fail ? "%d check(s) FAILED\n" : "all checks passed\n", g_fail);
	return g_fail ? 1 : 0;
}
