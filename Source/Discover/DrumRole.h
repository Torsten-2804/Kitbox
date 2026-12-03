//
//  DrumRole.h
//  Kitbox
//
//  What a pad is for when Discover fills it: a kick, a closed hat, a clap. A
//  role is what a random pick searches for and what keeps a variation of the
//  snare a snare. The default layout follows the panel's row colours - Kick,
//  Snare, Hat, Perc - so a freshly discovered kit reads the way the legend
//  says.
//

#pragma once

#include <juce_core/juce_core.h>

#include <array>

namespace discover
{
    enum class DrumRole
    {
        none, kick, sub, tom, snare, clap, rim, hatClosed, hatOpen, cymbal, shaker, perc, fx
    };

    inline constexpr std::array<DrumRole, 12> allRoles {
        DrumRole::kick, DrumRole::sub, DrumRole::tom, DrumRole::snare, DrumRole::clap, DrumRole::rim,
        DrumRole::hatClosed, DrumRole::hatOpen, DrumRole::cymbal, DrumRole::shaker, DrumRole::perc, DrumRole::fx
    };

    struct RoleInfo
    {
        const char* id;      // stored in sessions; never renamed
        const char* label;   // shown on the panel
        const char* query;   // the search terms a backend starts from
        double maxSeconds;   // one-shots only: longer sounds are not drums
    };

    inline RoleInfo info (DrumRole role)
    {
        switch (role)
        {
            case DrumRole::kick:      return { "kick",      "Kick",       "kick drum",     1.5 };
            case DrumRole::sub:       return { "sub",       "808",        "808 kick",      3.0 };
            case DrumRole::tom:       return { "tom",       "Tom",        "tom drum",      2.0 };
            case DrumRole::snare:     return { "snare",     "Snare",      "snare drum",    1.5 };
            case DrumRole::clap:      return { "clap",      "Clap",       "clap",          1.5 };
            case DrumRole::rim:       return { "rim",       "Rim",        "rimshot",       1.0 };
            case DrumRole::hatClosed: return { "hatClosed", "Hat",        "closed hihat",  1.0 };
            case DrumRole::hatOpen:   return { "hatOpen",   "Open Hat",   "open hihat",    3.0 };
            case DrumRole::cymbal:    return { "cymbal",    "Cymbal",     "cymbal",        5.0 };
            case DrumRole::shaker:    return { "shaker",    "Shaker",     "shaker",        1.5 };
            case DrumRole::perc:      return { "perc",      "Perc",       "percussion hit", 2.0 };
            case DrumRole::fx:        return { "fx",        "FX",         "drum fx hit",   3.0 };
            case DrumRole::none:      break;
        }
        return { "none", "None", "", 0.0 };
    }

    inline DrumRole roleFromId (const juce::String& id)
    {
        for (auto role : allRoles)
            if (id == info (role).id)
                return role;
        return DrumRole::none;
    }

    /** Pads 1-16, row by row: Kick, Snare, Hat and Perc rows, as the legend. */
    inline DrumRole defaultRole (int pad)
    {
        static constexpr std::array<DrumRole, 16> layout {
            DrumRole::kick,      DrumRole::kick,      DrumRole::sub,     DrumRole::tom,
            DrumRole::snare,     DrumRole::snare,     DrumRole::clap,    DrumRole::rim,
            DrumRole::hatClosed, DrumRole::hatClosed, DrumRole::hatOpen, DrumRole::cymbal,
            DrumRole::shaker,    DrumRole::perc,      DrumRole::perc,    DrumRole::fx
        };
        return pad >= 0 && pad < (int) layout.size() ? layout[(size_t) pad] : DrumRole::none;
    }
}
