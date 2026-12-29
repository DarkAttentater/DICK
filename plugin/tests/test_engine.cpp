#include <dick/ListGate.h>
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>

#include "dick_fx/Engine.h"
#include "dick_fx/TypeClass.h"

using namespace dick::fx;

namespace
{
	Facts MakeFacts(const char* a_effectPlugin, std::uint32_t a_effectId, const char* a_sourcePlugin, std::uint32_t a_sourceId, const char* a_sourceName, SourceKind a_kind = SourceKind::Ability)
	{
		Facts f;
		f.effect.form = { a_effectPlugin, a_effectId };
		f.source.form = { a_sourcePlugin, a_sourceId };
		f.source.name = a_sourceName;
		f.source.kind = a_kind;
		return f;
	}

	bool HasSeverity(const Diagnostics& d, Severity s)
	{
		for (const auto& x : d) {
			if (x.severity == s) {
				return true;
			}
		}
		return false;
	}

	Engine LoadOne(const std::string& a_json, Diagnostics* a_diag = nullptr, ParseOptions a_opt = {})
	{
		Engine e;
		auto   d = e.LoadFiles({ { "test.json", a_json } }, a_opt);
		if (a_diag) {
			*a_diag = d;
		}
		return e;
	}
}

TEST_CASE("same effect, different source gives different icon")
{
	const auto json = R"({
	  "version": 1,
	  "rules": [
	    { "id": "akatosh", "match": { "effect": { "form": "Skyrim.esm|0x0ABCDE" }, "source": { "form": "Skyrim.esm|0x100000" } },
	      "assign": { "iconLabel": "deity_akatosh" } },
	    { "id": "circlet", "match": { "effect": { "form": "Skyrim.esm|0x0ABCDE" }, "source": { "kind": "enchantment" } },
	      "assign": { "iconLabel": "skill_experience" } }
	  ] })";
	Diagnostics d;
	auto        e = LoadOne(json, &d);
	CHECK(e.RuleCount() == 2);
	CHECK_FALSE(HasSeverity(d, Severity::Error));

	auto a = e.Resolve(MakeFacts("skyrim.esm", 0xABCDE, "skyrim.esm", 0x100000, "Blessing of Akatosh"));
	REQUIRE(a);
	CHECK(*a->iconLabel == "deity_akatosh");

	auto b = e.Resolve(MakeFacts("skyrim.esm", 0xABCDE, "skyrim.esm", 0x200000, "Elven Armored Circlet of Experience", SourceKind::Enchantment));
	REQUIRE(b);
	CHECK(*b->iconLabel == "skill_experience");

	CHECK_FALSE(e.Resolve(MakeFacts("skyrim.esm", 0x111, "skyrim.esm", 0x100000, "Other")));
}

TEST_CASE("priority beats order, later wins ties")
{
	const auto json = R"({ "version": 1, "rules": [
	  { "id": "a", "priority": 5, "match": { "plugin": "x.esp" }, "assign": { "iconLabel": "A" } },
	  { "id": "b", "match": { "plugin": "x.esp" }, "assign": { "iconLabel": "B" } },
	  { "id": "c", "match": { "plugin": "x.esp" }, "assign": { "iconLabel": "C" } } ] })";
	auto e = LoadOne(json);
	CHECK(*e.Resolve(MakeFacts("a.esp", 1, "x.esp", 1, "n"))->iconLabel == "A");

	const auto json2 = R"({ "version": 1, "rules": [
	  { "match": { "plugin": "x.esp" }, "assign": { "iconLabel": "B" } },
	  { "match": { "plugin": "x.esp" }, "assign": { "iconLabel": "C" } } ] })";
	auto e2 = LoadOne(json2);
	CHECK(*e2.Resolve(MakeFacts("a.esp", 1, "x.esp", 1, "n"))->iconLabel == "C");
}

TEST_CASE("later file overrides earlier file")
{
	Engine e;
	e.LoadFiles({ { "a.json", R"({ "version": 1, "rules": [ { "match": { "plugin": "x.esp" }, "assign": { "iconLabel": "first" } } ] })" },
					{ "b.json", R"({ "version": 1, "rules": [ { "match": { "plugin": "x.esp" }, "assign": { "iconLabel": "second" } } ] })" } },
		{});
	CHECK(*e.Resolve(MakeFacts("a.esp", 1, "x.esp", 1, "n"))->iconLabel == "second");
}

TEST_CASE("name matching: exact, contains, regex, all case-insensitive")
{
	const auto json = R"({ "version": 1, "rules": [
	  { "id": "exact", "match": { "source": { "name": "Agent of Mara" } }, "assign": { "iconLabel": "mara" } },
	  { "id": "contains", "match": { "source": { "name": { "contains": "beastblood" } } }, "assign": { "iconLabel": "beast" } },
	  { "id": "regex", "match": { "source": { "name": { "regex": "^Follower of (Mephala|Boethiah)$" } } }, "assign": { "iconLabel": "devotee" } } ] })";
	auto e = LoadOne(json);
	CHECK(*e.Resolve(MakeFacts("a", 1, "b", 1, "agent of mara"))->iconLabel == "mara");
	CHECK(*e.Resolve(MakeFacts("a", 1, "b", 2, "Ancient BeastBlood Boon"))->iconLabel == "beast");
	CHECK(*e.Resolve(MakeFacts("a", 1, "b", 3, "Follower of Boethiah"))->iconLabel == "devotee");
	CHECK_FALSE(e.Resolve(MakeFacts("a", 1, "b", 4, "Follower of Azura")));
}

TEST_CASE("keywords, detrimental, caster and worn item")
{
	const auto json = R"({ "version": 1, "rules": [
	  { "id": "k", "match": { "effect": { "keywords": ["MagicDamageFire"], "detrimental": true }, "caster": "player" }, "assign": { "iconLabel": "fire" } },
	  { "id": "w", "match": { "worn": { "form": "Skyrim.esm|0x000010" } }, "assign": { "iconLabel": "worn" } } ] })";
	auto e = LoadOne(json);

	auto f = MakeFacts("a", 1, "b", 1, "n");
	f.effect.keywords = { "magicdamagefire", "Other" };
	f.effect.detrimental = true;
	f.caster.kind = CasterKind::Player;
	CHECK(*e.Resolve(f)->iconLabel == "fire");

	f.caster.kind = CasterKind::Follower;
	f.effect.form.id = 2;  // new cache entry
	CHECK_FALSE(e.Resolve(f));

	auto g = MakeFacts("a", 9, "b", 9, "n");
	g.worn = { true, { "skyrim.esm", 0x10 }, {} };
	CHECK(*e.Resolve(g)->iconLabel == "worn");
}

TEST_CASE("anyOf / allOf / not")
{
	const auto json = R"({ "version": 1, "rules": [
	  { "id": "x", "match": { "anyOf": [ { "plugin": "a.esp" }, { "plugin": "b.esp" } ], "not": { "source": { "kind": "potion" } } },
	    "assign": { "iconLabel": "ok" } } ] })";
	auto e = LoadOne(json);
	CHECK(e.Resolve(MakeFacts("e", 1, "a.esp", 1, "n", SourceKind::Spell)));
	CHECK(e.Resolve(MakeFacts("e", 1, "b.esp", 1, "n", SourceKind::Spell)));
	CHECK_FALSE(e.Resolve(MakeFacts("e", 1, "c.esp", 1, "n", SourceKind::Spell)));
	CHECK_FALSE(e.Resolve(MakeFacts("e", 1, "a.esp", 2, "n", SourceKind::Potion)));
}

TEST_CASE("bad rules are skipped with a clear message, good ones survive")
{
	const auto json = R"({ "version": 1, "rules": [
	  { "id": "badform", "match": { "effect": { "form": "nonsense" } }, "assign": { "iconLabel": "x" } },
	  { "id": "badregex", "match": { "source": { "name": { "regex": "(" } } }, "assign": { "iconLabel": "x" } },
	  { "id": "empty", "match": {}, "assign": { "iconLabel": "x" } },
	  { "id": "noassign", "match": { "plugin": "a.esp" }, "assign": {} },
	  { "id": "badkind", "match": { "source": { "kind": "banana" } }, "assign": { "iconLabel": "x" } },
	  { "id": "good", "match": { "plugin": "a.esp" }, "assign": { "iconLabel": "yes" } } ] })";
	Diagnostics d;
	auto        e = LoadOne(json, &d);
	CHECK(e.RuleCount() == 1);
	CHECK(HasSeverity(d, Severity::Error));
	bool namedRule = false;
	for (const auto& x : d) {
		if (x.text.find("test.json: rule 0 [badform]") != std::string::npos) {
			namedRule = true;
		}
	}
	CHECK(namedRule);
	CHECK(*e.Resolve(MakeFacts("e", 1, "a.esp", 1, "n"))->iconLabel == "yes");
}

TEST_CASE("unknown keys warn by default and fail in strict mode")
{
	const auto json = R"({ "version": 1, "rules": [
	  { "match": { "plugin": "a.esp", "bogus": 1 }, "assign": { "iconLabel": "x" } } ] })";
	Diagnostics d;
	auto        e = LoadOne(json, &d);
	CHECK(e.RuleCount() == 1);
	CHECK(HasSeverity(d, Severity::Warn));
	CHECK_FALSE(HasSeverity(d, Severity::Error));

	auto s = LoadOne(json, &d, ParseOptions{ true });
	CHECK(s.RuleCount() == 0);
	CHECK(HasSeverity(d, Severity::Error));
}

TEST_CASE("file level errors do not throw")
{
	Diagnostics d;
	CHECK(LoadOne("{ not json", &d).RuleCount() == 0);
	CHECK(HasSeverity(d, Severity::Error));
	CHECK(LoadOne(R"({ "version": 2, "rules": [] })", &d).RuleCount() == 0);
	CHECK(HasSeverity(d, Severity::Error));
	CHECK(LoadOne(R"({ "rules": [] })", &d).RuleCount() == 0);
	CHECK(HasSeverity(d, Severity::Error));
	CHECK(LoadOne(R"([])", &d).RuleCount() == 0);
}

TEST_CASE("comments and $schema are accepted")
{
	const auto json = R"({
	  // authors like comments
	  "$schema": "./schema.json", "version": 1,
	  "rules": [ { "match": { "plugin": "a.esp" }, "assign": { "iconLabel": "x", "hide": false } } ] })";
	Diagnostics d;
	auto        e = LoadOne(json, &d);
	CHECK(e.RuleCount() == 1);
	CHECK_FALSE(HasSeverity(d, Severity::Error));
}

TEST_CASE("light plugin local ids compare by plugin and local id")
{
	const auto json = R"({ "version": 1, "rules": [
	  { "match": { "source": { "form": "Light.esl|0x800" } }, "assign": { "iconLabel": "esl" } } ] })";
	auto e = LoadOne(json);
	CHECK(e.Resolve(MakeFacts("e", 1, "light.esl", 0x800, "n")));
	CHECK_FALSE(e.Resolve(MakeFacts("e", 1, "light.esl", 0x801, "n")));
}

TEST_CASE("missing rule folder is only informational")
{
	Engine e;
	auto   d = e.LoadDirectory("Z:/definitely/not/here", {});
	CHECK_FALSE(HasSeverity(d, Severity::Error));
	CHECK(e.RuleCount() == 0);
}

TEST_CASE("iconFromWorn parses, and a low-priority generic gear rule yields to specific ones")
{
	const auto json = R"({ "version": 1, "rules": [
	  { "id": "gear", "priority": -10, "match": { "worn": {} }, "assign": { "iconFromWorn": true } },
	  { "id": "special", "match": { "worn": { "form": "Mod.esp|0x1182B" } }, "assign": { "iconLabel": "circlet", "iconFromWorn": true } },
	  { "id": "bad", "match": { "plugin": "x.esp" }, "assign": { "iconFromWorn": "yes" } } ] })";
	Diagnostics d;
	auto        e = LoadOne(json, &d);
	CHECK(e.RuleCount() == 2);
	CHECK(HasSeverity(d, Severity::Error));  // the bad one only

	auto f = MakeFacts("a", 1, "b", 1, "n");
	CHECK_FALSE(e.Resolve(f));  // no worn item: neither rule
	f.worn = { true, { "other.esp", 5 }, {} };
	auto generic = e.Resolve(f);
	REQUIRE(generic);
	CHECK(generic->iconFromWorn.value_or(false));
	CHECK_FALSE(generic->iconLabel);

	auto g = MakeFacts("a", 2, "b", 2, "n");
	g.worn = { true, { "mod.esp", 0x1182B }, {} };
	auto specific = e.Resolve(g);
	REQUIRE(specific);
	CHECK(*specific->iconLabel == "circlet");
}

TEST_CASE("LoadDirectory reads only top-level rule json: not profiles.json, _files or subfolders")
{
	namespace fs = std::filesystem;
	const auto root = fs::temp_directory_path() / "dick_test_effects";
	fs::remove_all(root);
	fs::create_directories(root / "Effects" / "cache");
	const auto write = [](const fs::path& p, const std::string& t) { std::ofstream(p, std::ios::binary) << t; };
	// DICK/profiles.json (sort data) sits next to Effects/, never inside it, but even a stray copy must not break loading
	write(root / "profiles.json", R"({ "profiles": [ 1, 2, 3 ] })");
	write(root / "Effects" / "a.json", R"({ "version": 1, "rules": [ { "id": "one", "match": { "plugin": "x.esp" }, "assign": { "iconLabel": "l1" } } ] })");
	write(root / "Effects" / "_example.json", R"({ "version": 1, "rules": [ { "id": "ex", "match": { "plugin": "x.esp" }, "assign": { "iconLabel": "l2" } } ] })");
	write(root / "Effects" / "cache" / "item-icon-labels.json", R"({ "labels": { "a|0x1": "b" } })");
	Engine e;
	auto   d = e.LoadDirectory(root / "Effects", {});
	CHECK_FALSE(HasSeverity(d, Severity::Error));
	CHECK(e.RuleCount() == 1);
	fs::remove_all(root);
}

// Type column: facts taken from a real heavily modded load order.
namespace
{
	Facts TypeFacts(SourceKind a_kind, const char* a_plugin, const char* a_name, const char* a_spellType = "")
	{
		Facts f;
		f.source.kind = a_kind;
		f.source.plugin = a_plugin;
		f.source.name = a_name;
		f.source.spellType = a_spellType;
		f.caster.kind = CasterKind::Player;
		return f;
	}
}

TEST_CASE("type column: built-in classification")
{
	const auto rules = DefaultTypeRules();
	CHECK(ClassifyType(TypeFacts(SourceKind::Ability, "wintersun - faiths of skyrim.esp", "Follower of Mephala", "ability"), rules) == "Faith");
	CHECK(ClassifyType(TypeFacts(SourceKind::Spell, "wintersun - faiths of skyrim.esp", "Blessing of Mehrunes Dagon", "spell"), rules) == "Faith");
	CHECK(ClassifyType(TypeFacts(SourceKind::Ability, "skyrim.esm", "Blessing of Talos", "ability"), rules) == "Blessing");
	CHECK(ClassifyType(TypeFacts(SourceKind::Ability, "freyr - integrated standing stones of skyrim.esp", "The Warrior Stone", "ability"), rules) == "Standing Stone");
	CHECK(ClassifyType(TypeFacts(SourceKind::Ability, "skyrim.esm", "Beastblood", "ability"), rules) == "Curse");
	CHECK(ClassifyType(TypeFacts(SourceKind::Ability, "ccmtysse001-knightsofthenine.esl", "Relics of the Crusader", "ability"), rules) == "Creation Club");
	CHECK(ClassifyType(TypeFacts(SourceKind::Ability, "heelsfix.esp", "Heels Fix Ability", "ability"), rules) == "Ability");
	CHECK(ClassifyType(TypeFacts(SourceKind::Spell, "skyrim.esm", "Flames", "spell"), rules) == "Spell");
	CHECK(ClassifyType(TypeFacts(SourceKind::Power, "skyrim.esm", "Voice of the Emperor", "power"), rules) == "Power");
	CHECK(ClassifyType(TypeFacts(SourceKind::Power, "skyrim.esm", "Unrelenting Force", "voicePower"), rules) == "Shout");
	CHECK(ClassifyType(TypeFacts(SourceKind::Disease, "skyrim.esm", "Ataxia", "disease"), rules) == "Disease");
}

TEST_CASE("type column: how an ability reaches the player beats names")
{
	const auto rules = DefaultTypeRules();
	auto       f = TypeFacts(SourceKind::Ability, "ordinator - perks of skyrim.esp", "Ambush Predator", "ability");
	f.source.perk = "skill";
	CHECK(ClassifyType(f, rules) == "Skill Perk");
	f.source.perk = "unique";
	CHECK(ClassifyType(f, rules) == "Unique Perk");
	auto race = TypeFacts(SourceKind::Ability, "mannaz - integrated races of skyrim.esp", "Ashborn", "ability");
	race.source.racial = true;
	CHECK(ClassifyType(race, rules) == "Racial");
	auto stone = TypeFacts(SourceKind::Ability, "skyrim.esm", "Blessing of Arkay", "ability");
	stone.source.racial = true;  // a race granting a blessing-named ability is still racial
	CHECK(ClassifyType(stone, rules) == "Racial");
}

TEST_CASE("type column: items, gear and other casters")
{
	const auto rules = DefaultTypeRules();
	auto       gear = TypeFacts(SourceKind::Enchantment, "skyrim.esm", "Fortify Archery");
	gear.worn.present = true;
	CHECK(ClassifyType(gear, rules) == "Enchantment");
	auto set = TypeFacts(SourceKind::Ability, "skyrim.esm", "Nightingale Armor Full Set", "ability");
	set.worn.present = true;
	CHECK(ClassifyType(set, rules) == "Gear");
	auto food = TypeFacts(SourceKind::Potion, "skyrim.esm", "Venison Stew");
	food.source.food = true;
	CHECK(ClassifyType(food, rules) == "Food");
	auto poison = TypeFacts(SourceKind::Potion, "skyrim.esm", "Deadly Poison");
	poison.source.poison = true;
	CHECK(ClassifyType(poison, rules) == "Poison");
	CHECK(ClassifyType(TypeFacts(SourceKind::Potion, "skyrim.esm", "Potion of Health"), rules) == "Potion");
	auto frost = TypeFacts(SourceKind::Spell, "skyrim.esm", "Frostbite", "spell");
	frost.caster.kind = CasterKind::Other;
	CHECK(ClassifyType(frost, rules) == "Cast by other");
}

TEST_CASE("type column: user rules come first")
{
	std::string error;
	const auto  user = ParseTypeRules(R"({ "types": [ { "type": "Hidden helper", "pluginRegex": "^heelsfix" }, { "type": "Faith", "plugin": ["sacrosanct"] } ] })", error);
	CHECK(error.empty());
	const auto rules = Combine(user, DefaultTypeRules());
	CHECK(ClassifyType(TypeFacts(SourceKind::Ability, "heelsfix.esp", "Heels Fix Ability", "ability"), rules) == "Hidden helper");
	CHECK(ClassifyType(TypeFacts(SourceKind::Ability, "sacrosanct - vampires of skyrim.esp", "Something", "ability"), rules) == "Faith");
	std::string bad;
	CHECK(ParseTypeRules("{ nope", bad).rules.empty());
	CHECK(!bad.empty());
}

TEST_CASE("type column: a perk of the same name is weaker evidence than rules")
{
	const auto rules = DefaultTypeRules();
	auto       smith = TypeFacts(SourceKind::Ability, "ordinator - perks of skyrim.esp", "Expert Smithing", "ability");
	smith.source.perkByName = "skill";
	CHECK(ClassifyType(smith, rules) == "Skill Perk");
	auto beast = TypeFacts(SourceKind::Ability, "skyrim.esm", "Beastblood", "ability");
	beast.source.perkByName = "unique";
	CHECK(ClassifyType(beast, rules) == "Curse");
	auto unique = TypeFacts(SourceKind::Ability, "some mod.esp", "Shadow Step", "ability");
	unique.source.perkByName = "unique";
	CHECK(ClassifyType(unique, rules) == "Unique Perk");
}

TEST_CASE("list gate walks a list only when it changed")
{
	dick::ListGate gate;
	CHECK(gate.Check({ 0, 500, false }) == dick::ListPass::kFresh);
	CHECK(gate.Check({ 0, 500, true }) == dick::ListPass::kSkip);
	CHECK(gate.Check({ 2, 500, true }) == dick::ListPass::kChanged);  // other tab
	CHECK(gate.Check({ 2, 499, true }) == dick::ListPass::kChanged);  // item gone
	CHECK(gate.Check({ 2, 499, false }) == dick::ListPass::kChanged);  // rows rebuilt
	CHECK(gate.Check({ 2, 499, true }) == dick::ListPass::kSkip);
	gate.Reset();
	CHECK(gate.Check({ 2, 499, true }) == dick::ListPass::kFresh);
}
