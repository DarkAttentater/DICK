#include "dick/SortRender.h"

#include <algorithm>
#include <cstdio>
#include <cctype>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>

namespace dick
{
	namespace
	{
		std::string Lower(std::string s)
		{
			std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return s;
		}

		std::string Trim(const std::string& s)
		{
			const auto b = s.find_first_not_of(" \t\r\n");
			if (b == std::string::npos) {
				return {};
			}
			const auto e = s.find_last_not_of(" \t\r\n");
			return s.substr(b, e - b + 1);
		}

		void Warn(std::vector<std::string>* w, const std::string& m)
		{
			if (w) {
				w->push_back(m);
			}
		}

		// "<'a', 'b'>"
		std::string Attrs(const nlohmann::json& tokens)
		{
			std::string s = "<";
			bool        first = true;
			for (const auto& t : tokens) {
				if (!first) {
					s += ", ";
				}
				first = false;
				s += "'" + t.at(0).get<std::string>() + "'";
			}
			return s + ">";
		}

		// "<{ASCENDING | NUMERIC}, {DESCENDING | NUMERIC}>"
		std::string Options(const nlohmann::json& tokens)
		{
			std::string s = "<";
			bool        first = true;
			for (const auto& t : tokens) {
				if (!first) {
					s += ", ";
				}
				first = false;
				s += "{" + t.at(1).get<std::string>() + "}";
			}
			return s + ">";
		}

		// The reverse order (arrow down) of a sort: every rule turned round. The equipped / read tokens are not rules of the order and keep their direction.
		nlohmann::json ReverseTokens(const nlohmann::json& tokens)
		{
			auto swapWord = [](std::string s, const std::string& a, const std::string& b) {
				const auto pos = s.find(a);
				if (pos != std::string::npos) {
					s.replace(pos, a.size(), b);
				}
				return s;
			};
			nlohmann::json out = nlohmann::json::array();
			for (const auto& t : tokens) {
				const auto name = t.at(0).get<std::string>();
				auto       opt = t.at(1).get<std::string>();
				if (name != "isEquipped" && name != "equipState" && name != "isRead") {
					if (opt.find("DESCENDING") != std::string::npos) {
						opt = swapWord(opt, "DESCENDING", "ASCENDING");
					} else {
						opt = swapWord(opt, "ASCENDING", "DESCENDING");
					}
				}
				out.push_back(nlohmann::json::array({ name, opt }));
			}
			return out;
		}

		// Custom order: the level settings pick one choice each (index into chain.choices; a choice without "token" means "none"),
		// duplicates of an attribute are ignored, then the tail tokens (name tie-breakers) are appended when not already present.
		nlohmann::json CustomTokens(const nlohmann::json& a_chain, const Ini& a_settings)
		{
			const auto& choices = a_chain.at("choices");
			const auto  defaults = a_chain.value("levelDefaults", nlohmann::json::array());
			nlohmann::json tokens = nlohmann::json::array();
			std::vector<std::string> used;
			const auto add = [&](const nlohmann::json& t) {
				const auto name = t.at(0).get<std::string>();
				if (std::find(used.begin(), used.end(), name) == used.end()) {
					used.push_back(name);
					tokens.push_back(t);
				}
			};
			for (const auto& t : a_chain.value("prefix", nlohmann::json::array())) {
				add(t);
			}
			size_t i = 0;
			for (const auto& level : a_chain.at("levels")) {
				const int def = i < defaults.size() ? defaults[i].get<int>() : 0;
				++i;
				const int v = a_settings.GetInt(level.get<std::string>(), def);
				if (v < 0 || v >= static_cast<int>(choices.size())) {
					continue;  // out of range: treated as "none"
				}
				// a choice is "none" (no tokens), "token": [attr, options] or "tokens": [[attr, options], ...]
				if (choices[v].contains("token")) {
					add(choices[v].at("token"));
				}
				for (const auto& t : choices[v].value("tokens", nlohmann::json::array())) {
					add(t);
				}
			}
			for (const auto& t : a_chain.value("tail", nlohmann::json::array())) {
				add(t);
			}
			return tokens;
		}
	}

	Ini Ini::Parse(const std::string& a_text)
	{
		Ini                ini;
		std::string        section;
		std::istringstream in(a_text);
		std::string        line;
		bool               firstLine = true;
		while (std::getline(in, line)) {
			if (firstLine && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF) {
				line.erase(0, 3);  // UTF-8 BOM
			}
			firstLine = false;
			line = Trim(line);
			if (line.empty() || line[0] == ';' || line[0] == '#') {
				continue;
			}
			if (line.front() == '[' && line.back() == ']') {
				section = Lower(Trim(line.substr(1, line.size() - 2)));
				continue;
			}
			const auto eq = line.find('=');
			if (eq == std::string::npos) {
				continue;
			}
			auto key = Lower(Trim(line.substr(0, eq)));
			auto val = Trim(line.substr(eq + 1));
			const auto sc = val.find(" ;");
			if (sc != std::string::npos) {
				val = Trim(val.substr(0, sc));
			}
			ini.values[section + "/" + key] = val;
		}
		return ini;
	}

	void Ini::Overlay(const Ini& a_other)
	{
		for (const auto& [k, v] : a_other.values) {
			values[k] = v;
		}
	}

	int Ini::GetInt(const std::string& a_key, int a_default) const
	{
		const auto it = values.find(Lower(a_key));
		if (it == values.end()) {
			return a_default;
		}
		try {
			return std::stoi(it->second);
		} catch (...) {
			return a_default;
		}
	}

	std::string RenderConfig(const std::string& a_base, const nlohmann::json& a_profiles, const Ini& a_settings, std::vector<std::string>* a_warnings)
	{
		// line key ("columns.x.state1.sortAttributes") -> replacement right-hand side
		std::map<std::string, std::string> edits;

		const auto equipped = a_profiles.value("equippedFirst", nlohmann::json::object());
		const bool equippedOn = !equipped.empty() && a_settings.GetInt(equipped.value("setting", ""), equipped.value("default", 0)) != 0;
		std::vector<std::string> equippedCols;
		if (equipped.contains("columns")) {
			equippedCols = equipped["columns"].get<std::vector<std::string>>();
		}

		for (const auto& chain : a_profiles.value("chains", nlohmann::json::array())) {
			const auto  column = chain.at("column").get<std::string>();
			const auto& options = chain.at("options");
			if (options.empty()) {
				continue;
			}
			// Optional extra choice after the presets: "custom", whose state1 is built from the level settings (see CustomTokens).
			const bool hasCustom = chain.contains("choices") && chain.contains("levels");
			const int  presetCount = static_cast<int>(options.size());
			const int  maxIdx = presetCount + (hasCustom ? 1 : 0);
			int idx = a_settings.GetInt(chain.at("setting").get<std::string>(), chain.value("default", 0));
			if (idx < 0 || idx >= maxIdx) {
				Warn(a_warnings, "setting " + chain.at("setting").get<std::string>() + " is out of range (" + std::to_string(idx) + "), using the default");
				idx = std::clamp(chain.value("default", 0), 0, presetCount - 1);
			}
			const bool custom = hasCustom && idx == presetCount;
			// "equipped first": a chain with its own switch uses only that; otherwise the global one applies to the listed columns
			bool chainEquipped = equippedOn && std::find(equippedCols.begin(), equippedCols.end(), column) != equippedCols.end();
			if (chain.contains("equippedSetting")) {
				chainEquipped = !equipped.empty() && a_settings.GetInt(chain.at("equippedSetting").get<std::string>(), 0) != 0;
			}
			nlohmann::json forward;  // state1 (arrow up); state2 (arrow down) is the same order with every rule reversed
			for (const char* st : { "state1", "state2" }) {
				nlohmann::json tokens = options[custom ? 0 : idx].at("state1");
				if (custom) {
					tokens = CustomTokens(chain, a_settings);
				}
				if (std::string(st) == "state2") {
					tokens = ReverseTokens(forward);
				}
				if (chainEquipped && std::string(st) == "state1" && !equipped.empty()) {
					// a chain may list its own equipped tokens (Magic menu rows carry "equipState", inventory rows "isEquipped")
					nlohmann::json eq = nlohmann::json::array();
					if (chain.contains("equippedTokens")) {
						eq = chain["equippedTokens"];
					} else {
						eq.push_back(equipped.at("token"));
					}
					size_t pos = 0;
					for (const auto& e : eq) {
						bool has = false;
						for (const auto& t : tokens) {
							has = has || t.at(0) == e.at(0);
						}
						if (!has) {
							tokens.insert(tokens.begin() + static_cast<std::ptrdiff_t>(pos), e);
						}
						++pos;
					}
				}
				// 1.0.1 "unread first" (Books): read state leads the order, ahead of equipped. SkyUI's own direction (ascending = unread first).
				if (std::string(st) == "state1" && chain.contains("unreadSetting") && a_settings.GetInt(chain.at("unreadSetting").get<std::string>(), 0) != 0) {
					nlohmann::json ordered = nlohmann::json::array();
					ordered.push_back(nlohmann::json::array({ "isRead", "ASCENDING | NUMERIC" }));
					for (const auto& t : tokens) {
						if (t.at(0) != "isRead") {
							ordered.push_back(t);
						}
					}
					tokens = std::move(ordered);
				}
				if (std::string(st) == "state1") {
					forward = tokens;
				}
				const std::string pre = "columns." + column + "." + st;
				edits[pre + ".sortAttributes"] = Attrs(tokens);
				edits[pre + ".sortOptions"] = Options(tokens);
			}
		}

		// Extra columns (0.11.0-beta6): a switched-off column is removed from the view's column list, so it is not in the gear menu; on = listed and shown.
		// Old profiles (no "viewColumns") keep the plain hidden-flag switches.
		std::vector<std::vector<std::string>> visibleViews;
		std::map<std::string, bool>            baseHidden;  // columns.X.hidden in the base config
		std::set<std::string>                  wantHidden, wantShown;
		{
			std::istringstream hin(a_base);
			std::string        hl;
			while (std::getline(hin, hl)) {
				const auto eqh = hl.find('=');
				if (eqh == std::string::npos || hl.rfind("columns.", 0) != 0) {
					continue;
				}
				const auto key = Trim(hl.substr(0, eqh));
				if (key.size() > 7 && key.compare(key.size() - 7, 7, ".hidden") == 0) {
					baseHidden[key.substr(8, key.size() - 8 - 7)] = Trim(hl.substr(eqh + 1)).rfind("true", 0) == 0;
				}
			}
		}
		struct ViewList
		{
			std::string              view;
			std::vector<std::string> cols;      // every enabled column of the view, in order
			std::set<std::string>    overflow;  // columns that do not fit in the view (SkyUI draws at most kMaxShown)
			std::vector<std::string> shown;     // the columns that do fit, in order
		};
		std::vector<ViewList> viewLists;
		if (a_profiles.contains("viewColumns")) {
			constexpr int kMaxShown = 12;
			std::map<std::string, int> defaultOf;  // the profile's default of each column switch (the Active Effects Type column is on by default)
			for (const auto& h : a_profiles.value("hidden", nlohmann::json::array())) {
				defaultOf[h.value("setting", "")] = h.value("default", 0);
			}
			for (const auto& v : a_profiles["viewColumns"]) {
				ViewList vl;
				vl.view = v.at("view").get<std::string>();
				const auto optional = v.value("optional", nlohmann::json::object());
				for (const auto& c : v.at("columns")) {
					const auto name = c.get<std::string>();
					const auto key = optional.contains(name) ? optional.at(name).get<std::string>() : std::string();
					if (optional.contains(name) && a_settings.GetInt(key, defaultOf.count(key) ? defaultOf[key] : 0) == 0) {
						continue;
					}
					vl.cols.push_back(name);
				}
				// Columns SkyUI's own config hides do not count. If more than kMaxShown are left, the extras at the end are cut first, then
				// SkyUI's own columns from the end (the first three, equip, icon and name, always stay).
				std::vector<std::string> counted;
				for (std::size_t i = 0; i < vl.cols.size(); ++i) {
					const auto bh = baseHidden.find(vl.cols[i]);
					if (i >= 3 && ((bh != baseHidden.end() && bh->second && vl.cols[i] != "itemValWtColumn") || vl.cols[i] == "weaponEquipColumn")) {  // Value/Weight is drawn in game although the base config hides it
						continue;
					}
					counted.push_back(vl.cols[i]);
				}
				auto cut = [&](bool a_extras) {
					for (std::size_t i = counted.size(); i-- > 3 && static_cast<int>(counted.size() - vl.overflow.size()) > kMaxShown;) {
						if (vl.overflow.count(counted[i]) || optional.contains(counted[i]) != a_extras) {
							continue;
						}
						vl.overflow.insert(counted[i]);
					}
				};
				cut(true);
				cut(false);
				for (const auto& n : counted) {
					if (!vl.overflow.count(n)) {
						vl.shown.push_back(n);
					}
				}
				bool extrasOn = false;
				for (const auto& n : vl.cols) {
					extrasOn = extrasOn || optional.contains(n);
				}
				if (extrasOn) {
					visibleViews.push_back(vl.shown);
				}
				viewLists.push_back(std::move(vl));
			}
		} else {
			for (const auto& h : a_profiles.value("hidden", nlohmann::json::array())) {
				const int show = a_settings.GetInt(h.at("setting").get<std::string>(), h.value("default", 1));
				edits["columns." + h.at("column").get<std::string>() + ".hidden"] = show != 0 ? "false" : "true";
			}
		}

		// SkyUI keeps the ticked / unticked state of a column once per column, not once per view. A column that does not fit is listed
		// in the gear menu but starts unticked. If it fits in another view, that view keeps the original column and the views where it does
		// not fit get a copy of it ("<column>_ov") so ticking it in one place does not change the other.
		std::map<std::string, std::string> clones;  // copy name -> original
		std::set<std::string>              cloneVisible;  // copies that start ticked
		{
			std::set<std::string> fitsSomewhere;
			for (const auto& vl : viewLists) {
				fitsSomewhere.insert(vl.shown.begin(), vl.shown.end());
			}
			for (auto& vl : viewLists) {
				std::string list;
				for (const auto& name : vl.cols) {
					std::string use = name;
					// The Total columns get a copy of their own in every list except All, so ticking one in a tab does not change the other tabs.
					if ((name == "itemTValColumn" || name == "itemTWtColumn") && vl.view != "allItemView") {
						use = name + "_" + vl.view;
						clones[use] = name;
						if (!vl.overflow.count(name)) {
							cloneVisible.insert(use);
						}
					} else if (vl.overflow.count(name)) {
						if (fitsSomewhere.count(name)) {
							use = name + "_ov";
							clones[use] = name;
						} else {
							edits["columns." + name + ".hidden"] = "true";
						}
					}
					list += (list.empty() ? "" : ", ") + use;
				}
				edits["views." + vl.view + ".columns"] = "<" + list + ">";
			}
		}

		// Column widths are fractions of the list width and the name column gets what is left. When the switched-on columns of a view
		// add up to more than kMaxFixed, scale them down together so the name column always keeps room (a column shared by several views
		// takes the strongest scaling). Only views that show extra columns are touched; views that already fit are left alone.
		{
			constexpr double kMaxFixed = 0.78;
			std::map<std::string, double> widths;
			{
				std::istringstream win(a_base);
				std::string        wl;
				while (std::getline(win, wl)) {
					const auto eqw = wl.find('=');
					if (eqw == std::string::npos || wl.rfind("columns.", 0) != 0) {
						continue;
					}
					const auto key = Trim(wl.substr(0, eqw));
					if (key.size() > 6 && key.compare(key.size() - 6, 6, ".width") == 0) {
						try {
							widths[key.substr(8, key.size() - 8 - 6)] = std::stod(Trim(wl.substr(eqw + 1)));
						} catch (...) {
						}
					}
				}
			}
			std::map<std::string, double> factor;
			for (const auto& view : visibleViews) {
				double sum = 0.0;
				for (const auto& c : view) {
					if (const auto w = widths.find(c); w != widths.end()) {
						sum += w->second;
					}
				}
				const bool   hasFrom = std::find(view.begin(), view.end(), std::string("craftIngredientColumn")) != view.end();
				const double cap = hasFrom ? 0.66 : kMaxFixed;   // the FROM view keeps more room for the name
				if (sum > cap) {
					const double f = cap / sum;
					for (const auto& c : view) {
						if (widths.count(c)) {
							auto [it, fresh] = factor.try_emplace(c, f);
							it->second = std::min(it->second, f);
						}
					}
				}
			}
			for (const auto& [c, f] : factor) {
				char buf[32];
				std::snprintf(buf, sizeof(buf), "%.3f", widths[c] * f);
				edits["columns." + c + ".width"] = buf;
			}
		}

		std::string        out;
		out.reserve(a_base.size());
		std::istringstream in(a_base);
		std::string        line;
		std::map<std::string, bool> used;
		while (std::getline(in, line)) {
			// getline strips '\n' only; keep a trailing '\r'
			std::string cr;
			if (!line.empty() && line.back() == '\r') {
				cr = "\r";
				line.pop_back();
			}
			const auto eq = line.find('=');
			bool       replaced = false;
			if (eq != std::string::npos && line[0] != ';') {
				const auto key = Trim(line.substr(0, eq));
				const auto it = edits.find(key);
				if (it != edits.end()) {
					line = key + " = " + it->second;
					used[key] = true;
					replaced = true;
				}
			}
			(void)replaced;
			out += line + cr + "\n";
		}
		if (!clones.empty()) {
			std::vector<std::string> lines;
			{
				std::istringstream cin_(out);
				std::string        cl;
				while (std::getline(cin_, cl)) {
					lines.push_back(cl);
				}
			}
			for (const auto& [copy, orig] : clones) {
				const std::string prefix = "columns." + orig + ".";
				std::vector<std::string> block;
				std::size_t              last = 0;
				bool                     hadHidden = false;
				for (std::size_t i = 0; i < lines.size(); ++i) {
					if (lines[i].rfind(prefix, 0) != 0) {
						continue;
					}
					last = i;
					auto copyLine = "columns." + copy + "." + lines[i].substr(prefix.size());
					if (copyLine.rfind("columns." + copy + ".hidden", 0) == 0) {
						copyLine = "columns." + copy + (cloneVisible.count(copy) ? ".hidden = false" : ".hidden = true") + std::string(!lines[i].empty() && lines[i].back() == '\r' ? "\r" : "");
						hadHidden = true;
					}
					block.push_back(copyLine);
				}
				if (block.empty()) {
					Warn(a_warnings, "column to copy not found in config.base.txt: " + orig);
					continue;
				}
				if (!hadHidden) {
					block.push_back("columns." + copy + (cloneVisible.count(copy) ? ".hidden = false" : ".hidden = true"));
				}
				lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(last) + 1, block.begin(), block.end());
			}
			out.clear();
			for (const auto& l : lines) {
				out += l + "\n";
			}
		}
		if (!a_base.empty() && a_base.back() != '\n' && !out.empty()) {
			out.pop_back();  // base had no final newline
		}
		for (const auto& [k, v] : edits) {
			if (!used.count(k)) {
				Warn(a_warnings, "config line not found in config.base.txt: " + k);
			}
		}
		return out;
	}

	int SyncIcons(const std::filesystem::path& a_variantDir, const std::filesystem::path& a_targetDir, std::vector<std::string>* a_warnings)
	{
		namespace fs = std::filesystem;
		int       written = 0;
		std::error_code ec;
		if (!fs::is_directory(a_variantDir, ec)) {
			Warn(a_warnings, "icon variant folder missing: " + a_variantDir.string());
			return 0;
		}
		for (const auto& e : fs::directory_iterator(a_variantDir, ec)) {
			if (!e.is_regular_file() || e.path().extension() != ".svg") {
				continue;
			}
			bool ok = false;
			const auto src = ReadFile(e.path(), &ok);
			if (!ok) {
				Warn(a_warnings, "cannot read " + e.path().string());
				continue;
			}
			const auto dst = a_targetDir / e.path().filename();
			bool       dstOk = false;
			const auto cur = ReadFile(dst, &dstOk);
			if (dstOk && cur == src) {
				continue;
			}
			if (WriteFileInPlace(dst, src)) {
				++written;
			} else {
				Warn(a_warnings, "cannot write " + dst.string());
			}
		}
		return written;
	}

	// Inventory Injector only reads <plugin name>.json, so DICK.json is one file that is rebuilt from the master: a rule with "_icon" and "_set"
	// gets the icon keys back when the set is on; a rule whose assign ends up empty is dropped; the helper keys never reach the output.
	std::string BuildI4Rules(const std::string& a_master, const std::function<bool(const std::string&)>& a_isOn, bool* a_ok)
	{
		using ojson = nlohmann::ordered_json;
		auto doc = ojson::parse(a_master, nullptr, false, true);
		if (a_ok) {
			*a_ok = !doc.is_discarded() && doc.is_object() && doc.contains("rules") && doc["rules"].is_array();
		}
		if (doc.is_discarded() || !doc.is_object() || !doc.contains("rules") || !doc["rules"].is_array()) {
			return {};
		}
		ojson rules = ojson::array();
		for (auto rule : doc["rules"]) {
			if (rule.is_object() && rule.contains("_set")) {
				bool on = false;   // "_set" is a set key or a list of keys: the icon is on while any of them is on
				if (rule["_set"].is_string()) {
					on = a_isOn(rule["_set"].get<std::string>());
				} else if (rule["_set"].is_array()) {
					for (const auto& k : rule["_set"]) {
						if (k.is_string() && a_isOn(k.get<std::string>())) {
							on = true;
						}
					}
				}
				if (on && rule.contains("_icon") && rule["_icon"].is_object() && rule.contains("assign") && rule["assign"].is_object()) {
					for (const auto& [k, v] : rule["_icon"].items()) {
						rule["assign"][k] = v;
					}
				}
				rule.erase("_set");
				rule.erase("_icon");
				if (rule.contains("assign") && rule["assign"].is_object() && rule["assign"].empty()) {
					continue;
				}
			}
			rules.push_back(std::move(rule));
		}
		doc["rules"] = std::move(rules);
		return doc.dump(1) + "\n";
	}

	int SyncWheelIcons(const std::filesystem::path& a_root, const nlohmann::json& a_manifest, const std::function<bool(const std::string&)>& a_isOn,
		std::vector<std::string>* a_changed, std::vector<std::string>* a_warnings)
	{
		namespace fs = std::filesystem;
		if (!a_manifest.is_object() || !a_manifest.contains("sets") || !a_manifest["sets"].is_object() || !a_manifest.contains("custom_roots") || !a_manifest["custom_roots"].is_array() ||
			!a_manifest.contains("stash") || !a_manifest["stash"].is_string()) {
			Warn(a_warnings, "wheel icon manifest is incomplete");
			return 0;
		}
		const fs::path stash = a_root / fs::path(a_manifest["stash"].get<std::string>());
		int            moved = 0;
		int            rootIndex = 0;
		for (const auto& rootJson : a_manifest["custom_roots"]) {
			const int index = rootIndex++;
			if (!rootJson.is_string()) {
				continue;
			}
			const fs::path live = a_root / fs::path(rootJson.get<std::string>());
			std::error_code ec;
			if (!fs::is_directory(live, ec)) {
				continue;  // that mod is not installed
			}
			const fs::path stashDir = stash / std::to_string(index);
			for (const auto& [key, names] : a_manifest["sets"].items()) {
				if (!names.is_array()) {
					continue;
				}
				bool on = false;  // a key like "food+ingredients": the files stay while any of its sets is on
				for (std::size_t from = 0; from <= key.size();) {
					auto to = key.find('+', from);
					if (to == std::string::npos) {
						to = key.size();
					}
					on = on || a_isOn(key.substr(from, to - from));
					from = to + 1;
				}
				int n = 0;
				for (const auto& nameJson : names) {
					if (!nameJson.is_string()) {
						continue;
					}
					const auto name = nameJson.get<std::string>();
					const fs::path from = on ? stashDir / name : live / name;
					const fs::path to = on ? live / name : stashDir / name;
					if (!fs::exists(from, ec)) {
						continue;
					}
					if (on && fs::exists(to, ec)) {  // the mod was installed again: the live file is the newer one
						fs::remove(from, ec);
						continue;
					}
					fs::create_directories(to.parent_path(), ec);
					fs::remove(to, ec);
					fs::rename(from, to, ec);
					if (ec) {
						ec.clear();
						fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
						if (!ec) {
							fs::remove(from, ec);
						}
					}
					if (ec) {
						Warn(a_warnings, "could not move " + from.string() + ": " + ec.message());
						ec.clear();
						continue;
					}
					++n;
				}
				if (n > 0) {
					moved += n;
					if (a_changed) {
						a_changed->push_back("wheel icons '" + key + "' " + (on ? "restored" : "stashed") + ": " + std::to_string(n) + " files in " + live.generic_string());
					}
				}
			}
		}
		return moved;
	}

	int SyncRuleSets(const std::filesystem::path& a_root, const nlohmann::json& a_manifest, const std::function<bool(const std::string&)>& a_isOn,
		std::vector<std::string>* a_changed, std::vector<std::string>* a_warnings)
	{
		int written = 0;
		if (!a_manifest.is_object() || !a_manifest.contains("sets") || !a_manifest["sets"].is_array()) {
			Warn(a_warnings, "rule set manifest has no sets array");
			return 0;
		}
		for (const auto& set : a_manifest["sets"]) {
			if (!set.is_object() || !set.contains("key") || !set["key"].is_string() || !set.contains("files") || !set["files"].is_array()) {
				continue;
			}
			const std::string key = set["key"].get<std::string>();
			const bool        on = a_isOn(key);
			for (const auto& f : set["files"]) {
				if (!f.is_object() || !f.contains("live") || !f["live"].is_string() || !f.contains("master") || !f["master"].is_string()) {
					continue;
				}
				const auto live = a_root / f["live"].get<std::string>();
				std::string want;
				if (on) {
					bool       ok = false;
					const auto m = a_root / f["master"].get<std::string>();
					want = ReadFile(m, &ok);
					if (!ok) {
						Warn(a_warnings, "rule set master missing: " + m.string());
						continue;
					}
				} else {
					const bool png = f.value("kind", std::string("png")) == "png";
					want = png ? "{\"version\":1,\"rules\":[]}\n" : "{\"rules\":[]}\n";
				}
				bool       ok = false;
				const auto cur = ReadFile(live, &ok);
				if (ok && cur == want) {
					continue;
				}
				if (WriteFileInPlace(live, want)) {
					++written;
					if (a_changed) {
						a_changed->push_back("rule set '" + key + "' " + (on ? "on" : "off") + ": " + live.generic_string());
					}
				} else {
					Warn(a_warnings, "cannot write " + live.string());
				}
			}
		}
		if (a_manifest.contains("i4") && a_manifest["i4"].is_object() && a_manifest["i4"].contains("live") && a_manifest["i4"].contains("master")) {
			const auto live = a_root / a_manifest["i4"]["live"].get<std::string>();
			bool       ok = false;
			const auto m = a_root / a_manifest["i4"]["master"].get<std::string>();
			const auto master = ReadFile(m, &ok);
			bool       built = false;
			const auto want = ok ? BuildI4Rules(master, a_isOn, &built) : std::string();
			if (!ok || !built) {
				Warn(a_warnings, "Inventory Injector rule master missing or invalid: " + m.string());
			} else {
				bool       curOk = false;
				const auto cur = ReadFile(live, &curOk);
				if (!curOk || cur != want) {
					if (WriteFileInPlace(live, want)) {
						++written;
						if (a_changed) {
							a_changed->push_back("Inventory Injector rules rebuilt: " + live.generic_string());
						}
					} else {
						Warn(a_warnings, "cannot write " + live.string());
					}
				}
			}
		}
		return written;
	}

	std::string ReadFile(const std::filesystem::path& a_path, bool* a_ok)
	{
		std::ifstream f(a_path, std::ios::binary);
		if (!f) {
			if (a_ok) {
				*a_ok = false;
			}
			return {};
		}
		if (a_ok) {
			*a_ok = true;
		}
		return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
	}

	bool WriteFileInPlace(const std::filesystem::path& a_path, const std::string& a_text)
	{
		std::ofstream f(a_path, std::ios::binary | std::ios::trunc);
		if (!f) {
			return false;
		}
		f.write(a_text.data(), static_cast<std::streamsize>(a_text.size()));
		return static_cast<bool>(f);
	}
}
