#pragma once

// How a clip's stored .notes text differs from the text a client sent. The bus
// stores what the text parses to and writes it back in canonical form (SPEC
// §5.4), so write_clip tells the client when its own copy no longer matches.
// Layout (spacing, blank lines, the final newline, line endings, a byte order
// mark) changes in almost any text written by hand, and never matters to
// patch_clip, which matches notes, so it's only said, not listed (step 11).

#include <string>
#include <string_view>

namespace hocket::api
{
    struct TextChanges
    {
        // A short summary of what changed beyond layout, for an LLM reader,
        // e.g. "rewrote 2 lines as one: `1.1 C3 1/2 v80`, `1.1 E3 1/2 v80`
        // became `1.1      [C3 E3]  1/2   v80`; sorted the lines by position".
        // Empty when only the layout changed, or nothing did.
        std::string content;

        bool layout = false; // spacing, blank lines, the final newline, line endings or a byte order mark
    };

    TextChanges describeChanges (std::string_view sent, std::string_view stored);

    // What write_clip's and add_clip's results say: "Stored exactly as you
    // sent it.", "Stored as you sent it, apart from layout (spacing, blank
    // lines, line endings).", or "Stored in canonical form, which differs from
    // what you sent: <content>. read_clip returns the stored text."
    std::string storedNotice (std::string_view sent, std::string_view stored);
}
