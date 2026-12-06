#include "core/kits/KitLoads.h"

#include <algorithm>
#include <cstdio>

namespace hocket::kits
{
namespace
{
    // Each kit a drum sampler plays, once, in track order.
    std::vector<std::string> kitNames (const project::Project& project)
    {
        std::vector<std::string> names;

        for (const auto& track : project.tracks)
            for (const auto& device : track.devices)
                if (device.type == project::DeviceType::drumSampler && std::ranges::find (names, device.kit) == names.end())
                    names.push_back (device.kit);

        return names;
    }

    // "'a'", "'a' and 'b'", "'a', 'b' and 'c'"
    std::string quotedList (const std::vector<std::string>& names)
    {
        std::string text;

        for (std::size_t i = 0; i < names.size(); ++i)
            text += (i == 0 ? "" : i + 1 == names.size() ? " and " : ", ") + ("'" + names[i] + "'");

        return text;
    }
}

std::string kitsInUse (const project::Project& project, KitCatalog& catalog)
{
    std::vector<std::string> names;

    for (const auto& name : kitNames (project))
        if (catalog.find (name).kit != nullptr)
            names.push_back (name);

    return names.empty() ? std::string() : (names.size() == 1 ? "kit " : "kits ") + quotedList (names);
}

std::vector<LoadLine> describeLoads (const project::Project& project, KitCatalog& catalog, std::chrono::milliseconds took)
{
    std::vector<std::string> loaded;
    std::vector<LoadLine> problems;

    for (const auto& name : kitNames (project))
    {
        const auto* kit = catalog.find (name).kit;

        // One that isn't installed was said at the start, and never loads.
        if (kit == nullptr)
            continue;

        // It plays nothing, as if it were missing (SPEC §8.4): never "loaded".
        if (! kit->loaded.failed.empty())
        {
            problems.push_back ({ "Couldn't load kit '" + name + "': " + kit->loaded.failed + ", so its tracks are silent.", true });
            continue;
        }

        loaded.push_back (name);

        for (const auto& problem : kit->loaded.problems)
            problems.push_back ({ "Note: kit '" + name + "': " + problem + ".", true });

        for (const auto& loud : kit->loaded.overFullScale)
        {
            char peak[32];
            std::snprintf (peak, sizeof (peak), "%+.2f", loud.peak);
            problems.push_back ({ "Note: kit '" + name + "': piece " + loud.piece + "'s sample peaks at " + peak + " dBFS, above full scale.", true });
        }
    }

    std::vector<LoadLine> lines;

    if (! loaded.empty())
        lines.push_back ({ std::string (loaded.size() == 1 ? "Loaded kit " : "Loaded kits ") + quotedList (loaded) + " in " + std::to_string (took.count())
                           + " ms" });

    lines.insert (lines.end(), problems.begin(), problems.end());
    return lines;
}
}
