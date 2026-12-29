#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace dick
{
	// 1.0.1: Wheeler and Orbit Menu draw FID_<plugin>_0X<id>.svg for one item. The keywords DICK adds while the game loads come
	// too late for KID's wheel rules, so DICK writes these files itself for the items it tags.

	// Both wheel mods want a 512 x 512 size on the <svg> tag.
	inline std::string WheelSvg(std::string a_svg)
	{
		const auto start = a_svg.find("<svg");
		const auto end = start == std::string::npos ? start : a_svg.find('>', start);
		if (end == std::string::npos) {
			return a_svg;
		}
		auto tag = a_svg.substr(start, end - start);
		for (const std::string name : { " width=\"", " height=\"" }) {
			if (const auto at = tag.find(name); at != std::string::npos) {
				if (const auto close = tag.find('"', at + name.size()); close != std::string::npos) {
					tag.erase(at, close + 1 - at);
				}
			}
		}
		tag.insert(4, " width=\"512\" height=\"512\"");
		return a_svg.replace(start, end - start, tag);
	}

	// The Recent Loot rules file (PNG Icon Injector) with some forms moved to their icon; other forms keep theirs.
	// a_old: the file as it is. a_byIcon: icon -> forms. "" = nothing to change.
	inline std::string MergeIconRules(const std::string& a_old, const std::map<std::string, std::vector<std::string>>& a_byIcon)
	{
		auto doc = nlohmann::json::parse(a_old, nullptr, false);
		if (!doc.is_object() || !doc.contains("rules") || !doc["rules"].is_array()) {
			doc = { { "version", 1 }, { "rules", nlohmann::json::array() } };
		}
		std::map<std::string, std::string> target;  // form -> icon
		for (const auto& [icon, forms] : a_byIcon) {
			for (const auto& form : forms) {
				target[form] = icon;
			}
		}
		auto& rules = doc["rules"];
		bool  changed = false;
		for (auto& rule : rules) {
			const auto icon = rule.value("icon", std::string{});
			auto       kept = nlohmann::json::array();
			for (const auto& form : rule["match"]["form"]) {
				const auto it = target.find(form.get<std::string>());
				if (it == target.end()) {
					kept.push_back(form);
				} else if (it->second == icon) {
					kept.push_back(form);
					target.erase(it);  // already right
				} else {
					changed = true;
				}
			}
			rule["match"]["form"] = std::move(kept);
		}
		std::map<std::string, std::vector<std::string>> missing;
		for (const auto& [form, icon] : target) {
			missing[icon].push_back(form);
		}
		for (const auto& [icon, forms] : missing) {
			changed = true;
			auto it = std::find_if(rules.begin(), rules.end(), [&](const nlohmann::json& r) { return r.value("icon", std::string{}) == icon; });
			if (it == rules.end()) {
				rules.push_back({ { "match", { { "form", forms } } }, { "priority", 80 }, { "icon", icon } });
			} else {
				for (const auto& form : forms) {
					(*it)["match"]["form"].push_back(form);
				}
			}
		}
		for (auto it = rules.begin(); it != rules.end();) {
			it = (*it)["match"]["form"].empty() ? rules.erase(it) : it + 1;
		}
		return changed ? doc.dump(1) : std::string{};
	}

	struct WheelSync
	{
		int written = 0, removed = 0, kept = 0, folders = 0;  // kept: the item already has an icon file DICK did not write
	};

	// a_wanted: file name -> svg text. Only folders that hold DICK's wheel icons (KWD_DICK_*) get files. a_manifest remembers what
	// was written (path -> hash), so only those files are ever changed or removed again.
	inline WheelSync SyncTaggedWheelIcons(const std::filesystem::path& a_root, const std::map<std::string, std::string>& a_wanted,
		const std::filesystem::path& a_manifest, bool a_addOnly = false)  // add only: keep what an earlier pass wrote and is not in a_wanted
	{
		namespace fs = std::filesystem;
		const auto hash = [](const std::string& a_text) {
			std::uint64_t h = 14695981039346656037ull;
			for (const unsigned char c : a_text) {
				h = (h ^ c) * 1099511628211ull;
			}
			char out[17];
			std::snprintf(out, sizeof(out), "%016llx", static_cast<unsigned long long>(h));
			return std::string(out);
		};
		const auto read = [](const fs::path& a_path) {
			std::ifstream in(a_path, std::ios::binary);
			return std::string{ std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
		};

		WheelSync      result;
		nlohmann::json old = nlohmann::json::parse(read(a_root / a_manifest), nullptr, false);
		if (!old.is_object()) {
			old = nlohmann::json::object();
		}
		nlohmann::json now = a_addOnly ? old : nlohmann::json::object();
		std::error_code ec;
		for (const std::string folder : { "Data/SKSE/Plugins/wheeler/resources/icons_custom", "Data/SKSE/Plugins/Orbit Menu/icons_custom" }) {
			bool installed = false;
			for (fs::directory_iterator it(a_root / folder, ec), end; !ec && it != end; it.increment(ec)) {
				if (it->path().filename().string().starts_with("KWD_DICK_")) {
					installed = true;
					break;
				}
			}
			result.folders += installed ? 1 : 0;
			if (installed) {
				for (const auto& [name, svg] : a_wanted) {
					const auto relative = folder + "/" + name;
					const auto path = a_root / relative;
					const bool exists = fs::exists(path, ec);
					const auto current = exists ? read(path) : std::string{};
					const bool ours = old.contains(relative) && old[relative].is_string() && old[relative].get<std::string>() == hash(current);
					if (exists && !ours && current != svg) {
						++result.kept;
						continue;
					}
					if (!exists || current != svg) {
						std::ofstream out(path, std::ios::binary);
						out << svg;
						if (!out) {
							continue;
						}
						++result.written;
					} else if (!ours) {
						continue;  // the same file came with DICK: not ours to remove
					}
					now[relative] = hash(svg);
				}
			}
		}
		// what DICK wrote before and no longer wants
		for (const auto& [relative, value] : old.items()) {
			const auto path = a_root / relative;
			if (a_addOnly || now.contains(relative) || !value.is_string() || !fs::exists(path, ec)) {
				continue;
			}
			if (hash(read(path)) == value.get<std::string>() && fs::remove(path, ec)) {
				++result.removed;
			}
		}
		if (!now.empty() || !old.empty()) {
			fs::create_directories((a_root / a_manifest).parent_path(), ec);
			std::ofstream(a_root / a_manifest, std::ios::binary) << now.dump(1);
		}
		return result;
	}
}
