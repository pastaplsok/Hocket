#pragma once

// What hocket-headless --play says about the kits its project's drum samplers
// play, as they load before it plays (SPEC §8.4): kept here, out of the app,
// so tests can check it.

#include "core/kits/KitCatalog.h"
#include "core/project/Project.h"

#include <chrono>
#include <string>
#include <vector>

namespace hocket::kits
{
    // The installed kits the project's drum samplers play, for saying they're
    // loading: "kit 'electronic'", "kits 'electronic' and 'user/dusty-909'";
    // empty if there are none.
    std::string kitsInUse (const project::Project& project, KitCatalog& catalog);

    struct LoadLine
    {
        std::string text;
        bool problem = false; // it says something went wrong (for stderr)
    };

    // Once the kits in use have loaded, `took` after they started: which
    // loaded, which couldn't be, and what loading them found that their
    // headers couldn't say (samples the decoder refused, pieces that peak
    // above full scale), as the overview says it too.
    std::vector<LoadLine> describeLoads (const project::Project& project, KitCatalog& catalog, std::chrono::milliseconds took);
}
