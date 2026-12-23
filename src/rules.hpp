#pragma once

// Pure decisions of Knockouts Don't Count, no game or VISE calls, so they can
// be tested offline (tests/rules_tests.cpp).

#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

namespace kdc {

inline constexpr uint32_t kKeyJason = 0x257E5BACu; // joaat("jason")
inline constexpr uint32_t kKeyLucia = 0x2FE5AF54u; // joaat("lucia")

// The PLAYER::_ADD_STORY_CHARACTER_TEMPERAMENT_EVENT event the game sends when
// the player knocks someone unconscious (build 1.0.2.1): seen for store clerks
// during a robbery and for people in the street, with weapon knockouts (fist
// and stealth knockouts not confirmed). Each costs Criminal Profile points.
// A hit that leaves the target standing (0x09600885), wounds, kills and car
// hits send other events and are never touched.
inline constexpr uint32_t kKnockoutEvent = 0x5ADDCB2Cu;

// Checked in the detour, with nothing but the call's own arguments: may this
// call be held back for the tick to decide? Only the knockout event, only for
// Jason or Lucia, only with a target.
[[nodiscard]] constexpr bool is_block_candidate(bool enabled, uint32_t key, uint32_t event, uint64_t handle_lo,
                                                uint64_t handle_hi) noexcept
{
    return enabled && event == kKnockoutEvent && (key == kKeyJason || key == kKeyLucia) &&
           (handle_lo != 0u || handle_hi != 0u);
}

// The tick's answer for a held-back call. Each input is the native's answer:
// 1 yes, 0 no, -1 the native did not answer. Only a target that surely exists
// and is surely neither dead nor dying is blocked; anything unclear goes
// through to the game as it was (a knockout that ended in a death counts).
[[nodiscard]] constexpr bool should_block(int exists, int dead, int dying) noexcept
{
    return exists == 1 && dead == 0 && dying == 0;
}

// An ini value: only an explicit "off" word turns a switch off, so a typo keeps
// the default.
[[nodiscard]] inline bool parse_switch(std::string_view raw, bool fallback) noexcept
{
    std::string v;
    for (const char c : raw) {
        if (c == ';' || c == '#')
            break;
        if (!std::isspace(static_cast<unsigned char>(c)))
            v += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (v == "false" || v == "0" || v == "no" || v == "off")
        return false;
    if (v == "true" || v == "1" || v == "yes" || v == "on")
        return true;
    return fallback;
}

// `key = value` anywhere in the ini text (any section, any case, comments after
// ; or #). Missing key = fallback.
[[nodiscard]] inline bool ini_switch(std::string_view text, std::string_view key, bool fallback) noexcept
{
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos)
            end = text.size();
        const std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        size_t i = 0;
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i])))
            ++i;
        if (line.size() - i < key.size())
            continue;
        bool same = true;
        for (size_t k = 0; k < key.size(); ++k)
            same = same && std::tolower(static_cast<unsigned char>(line[i + k])) ==
                               std::tolower(static_cast<unsigned char>(key[k]));
        if (!same)
            continue;
        i += key.size();
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i])))
            ++i;
        if (i >= line.size() || line[i] != '=')
            continue;
        return parse_switch(line.substr(i + 1), fallback);
    }
    return fallback;
}

// A held call older than this when the tick decides is marked LATE in the log.
inline constexpr unsigned long long kLateMs = 10000;

// Hook placement retry: first retry after 2 s, the pause doubles up to 30 s,
// give up 180 s after the plugin loaded.
inline constexpr double kRetryFirstS = 2.0;
inline constexpr double kRetryMaxWaitS = 30.0;
inline constexpr double kRetryForS = 180.0;

[[nodiscard]] constexpr double next_retry_wait(double wait) noexcept
{
    const double next = wait * 2.0;
    return next > kRetryMaxWaitS ? kRetryMaxWaitS : next;
}

} // namespace kdc
