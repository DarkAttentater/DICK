#pragma once
// DICK sort menu core: pure C++ (no game types), so it can be unit-tested outside the game.
// Turns the MCM Helper settings into SkyUI config.txt sort/column lines and syncs the weapon icon variant files.
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace dick
{
	// Flat view of an MCM Helper settings ini: keys are "section/key", lower case.
	struct Ini
	{
		std::map<std::string, std::string> values;

		static Ini Parse(const std::string& a_text);
		void       Overlay(const Ini& a_other);  // a_other wins
		int        GetInt(const std::string& a_key, int a_default) const;
	};

	// Replaces the sort and hidden lines named in a_profiles inside a_base (the shipped config.txt).
	// Lines that are not named are copied unchanged, including line endings. Problems are appended to a_warnings.
	std::string RenderConfig(const std::string& a_base, const nlohmann::json& a_profiles, const Ini& a_settings, std::vector<std::string>* a_warnings);

	// Copies every *.svg from a_variantDir to a_targetDir when the bytes differ. Returns the number of files written.
	int SyncIcons(const std::filesystem::path& a_variantDir, const std::filesystem::path& a_targetDir, std::vector<std::string>* a_warnings);

	std::string ReadFile(const std::filesystem::path& a_path, bool* a_ok = nullptr);
	bool        WriteFileInPlace(const std::filesystem::path& a_path, const std::string& a_text);  // truncates, keeps the inode (hard links stay valid)
}
