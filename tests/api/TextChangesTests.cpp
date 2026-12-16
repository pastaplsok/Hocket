#include "api/TextChanges.h"
#include "core/notes/Notes.h"

#include <doctest/doctest.h>

using namespace hocket;
using api::describeChanges;
using api::storedNotice;

namespace
{
    // What the bus stores for this text, written back out.
    std::string canonical (std::string_view text)
    {
        const auto parsed = notes::parse (text);
        REQUIRE (parsed.clip);
        return notes::write (*parsed.clip);
    }

    // The changes to the notes' lines, beyond layout.
    std::string changesFor (std::string_view sent)
    {
        return describeChanges (sent, canonical (sent)).content;
    }

    bool layoutChanged (std::string_view sent)
    {
        return describeChanges (sent, canonical (sent)).layout;
    }

    std::string noticeFor (std::string_view sent)
    {
        return storedNotice (sent, canonical (sent));
    }

    constexpr std::string_view layoutOnly = "Stored as you sent it, apart from layout (spacing, blank lines, line endings).";
}

TEST_CASE ("canonical text has no changes")
{
    const std::string text = "@length 1bar\n\n1.1      C2    1/4   v100\n";
    REQUIRE (canonical (text) == text);
    CHECK (changesFor (text).empty());
    CHECK_FALSE (layoutChanged (text));
    CHECK (noticeFor (text) == "Stored exactly as you sent it.");
}

TEST_CASE ("layout alone: spacing inside lines, blank lines, the final newline, line endings and the byte order mark")
{
    for (const auto* sent : { "@length 1bar\n\n1.1 C2 1/4 v100\n",
                              "@length 1bar\n\n1.1      C2    1/4   v100   \n",
                              "@length 2bars\n\n1.1      C2    1/4   v100\n2.1      D2    1/4   v100",
                              "@length 1bar\n1.1      C2    1/4   v100\n\n\n",
                              "\xEF\xBB\xBF@length 1bar\r\n\r\n1.1      C2    1/4   v100\r\n" })
    {
        CAPTURE (std::string (sent));
        CHECK (changesFor (sent).empty());
        CHECK (layoutChanged (sent));
        CHECK (noticeFor (sent) == layoutOnly);
    }
}

TEST_CASE ("lines in the wrong order")
{
    CHECK (changesFor ("@length 1bar\n\n1.2      D2    1/4   v100\n1.1      C2    1/4   v100\n") == "sorted the lines by position");
    CHECK (noticeFor ("@length 1bar\n\n1.2      D2    1/4   v100\n1.1      C2    1/4   v100\n")
           == "Stored in canonical form, which differs from what you sent: sorted the lines by position. read_clip returns the stored text.");
}

TEST_CASE ("rewritten lines say what they became")
{
    CHECK (changesFor ("@length 1bar\n\n1.1.1    C2    2/8   v100\n") == "rewrote one line: `1.1.1 C2 2/8 v100` became `1.1      C2    1/4   v100`");

    CHECK (changesFor ("@length 1bar\n\n1.1      C3    1/2   v80\n1.1      E3    1/2   v80\n")
           == "rewrote 2 lines as one: `1.1 C3 1/2 v80`, `1.1 E3 1/2 v80` became `1.1      [C3 E3]  1/2   v80`");
}

TEST_CASE ("changes to the notes leave out the layout's")
{
    // Out of order, spaced and blank-lined anyhow, no final newline: only the order is said.
    const std::string sent = "@length 1bar\n1.2 D2 1/4 v100\n\n\n1.1 C2 1/4 v100";
    CHECK (changesFor (sent) == "sorted the lines by position");
    CHECK (layoutChanged (sent));
    CHECK (noticeFor (sent) == "Stored in canonical form, which differs from what you sent: sorted the lines by position. read_clip returns the stored text.");
}

TEST_CASE ("a missing @length line is added")
{
    CHECK (changesFor ("1.1      C2    1/4   v100\n") == "added `@length 1bar`");
    CHECK (layoutChanged ("1.1      C2    1/4   v100\n"));
}

TEST_CASE ("a summary lists at most three examples")
{
    const auto changes = changesFor ("@length 1bar\n\n1.1.1 C2 2/8 v100\n1.2.1 C2 2/8 v100\n1.3.1 C2 2/8 v100\n1.4.1 C2 2/8 v100\n1.4.3 C2 2/16 v100\n");

    CHECK (changes.starts_with ("rewrote 5 lines: `1.1.1 C2 2/8 v100`, `1.2.1 C2 2/8 v100`, `1.3.1 C2 2/8 v100` and 2 more became "
                                "`1.1      C2    1/4   v100`, `1.2      C2    1/4   v100`, `1.3      C2    1/4   v100` and 2 more"));
}
