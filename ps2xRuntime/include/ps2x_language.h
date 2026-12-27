// The game in other languages (ps2x_language.cpp).
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

constexpr int kPs2xLanguageCount = 5; // English (the American disc itself), French, German, Spanish, Italian

extern std::atomic<int> g_ps2xLanguage; // wanted from the next start of the game on

// Makes the language file from the two discs. "" when done, otherwise what went wrong, for the player.
std::string ps2xLanguageBuild(const std::filesystem::path &american, const std::filesystem::path &european, const std::filesystem::path &out,
                              std::atomic<uint64_t> &at, std::atomic<uint64_t> &all, const std::atomic<bool> &stop);
bool ps2xLanguageFileGood(const std::filesystem::path &file);
void ps2xLanguageOpen(const std::filesystem::path &file);     // before the game reads anything
bool ps2xLanguageActive();
// Disc reads: true when the sectors lie in the language file. Otherwise the caller reads the disc and hands the data to
// ps2xLanguagePatch, which turns the directory entries of translated files towards the language file.
bool ps2xLanguageRead(uint32_t sector, uint8_t *to, size_t bytes);
void ps2xLanguagePatch(uint32_t sector, uint8_t *data, size_t bytes);
int ps2xAccentWidth(uint32_t glyph);                          // of 16, 0: not an accented letter
