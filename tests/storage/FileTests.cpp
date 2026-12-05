// The platform layer's file writes that saving is built on (SPEC §4.5), in a
// folder with a non-ASCII name (CLAUDE.md).

#include "common/TemporaryFolder.h"
#include "core/Paths.h"
#include "core/project/FileStamp.h"
#include "platform/Platform.h"

#include <doctest/doctest.h>

#include <fstream>

using namespace hocket;

namespace
{
    std::filesystem::path in (const testing::TemporaryFolder& folder, const std::string& name)
    {
        return folder.path / pathFromUtf8 (name);
    }
}

TEST_CASE ("writeFileToDisk writes the bytes exactly, replacing any file of that name")
{
    const testing::TemporaryFolder folder (testing::unicodeName);
    const auto file = in (folder, "über " + testing::unicodeName + ".notes");
    const std::string bytes ("line one\r\nline two\n\0 and after a zero byte", 42);

    REQUIRE (platform::writeFileToDisk (file, "something longer than what replaces it, to see it's cut short").empty());
    REQUIRE (platform::writeFileToDisk (file, bytes).empty());
    CHECK (readTextFile (file) == bytes);

    SUBCASE ("an empty file")
    {
        REQUIRE (platform::writeFileToDisk (file, "").empty());
        CHECK (readTextFile (file) == "");
    }
}

TEST_CASE ("writeFileToDisk fails in a folder that isn't there, and leaves nothing")
{
    const testing::TemporaryFolder folder (testing::unicodeName);
    const auto file = in (folder, "missing/file.notes");

    CHECK_FALSE (platform::writeFileToDisk (file, "text").empty());
    CHECK_FALSE (std::filesystem::exists (file));
}

TEST_CASE ("replaceFile puts one file in place of another, or where none was")
{
    const testing::TemporaryFolder folder (testing::unicodeName);
    const auto from = in (folder, "neu " + testing::unicodeName);
    const auto to = in (folder, "alt " + testing::unicodeName);

    REQUIRE (platform::writeFileToDisk (from, "new").empty());

    SUBCASE ("replacing")
    {
        REQUIRE (platform::writeFileToDisk (to, "old text").empty());
        CHECK (platform::replaceFile (from, to).empty());
    }

    SUBCASE ("where none was")
    {
        CHECK (platform::replaceFile (from, to).empty());
    }

    CHECK (readTextFile (to) == "new");
    CHECK_FALSE (std::filesystem::exists (from));
}

TEST_CASE ("replaceFile and moveFile keep a file's stamp, and flushing the rename changes no date: saves tell their own files by it")
{
    const testing::TemporaryFolder folder (testing::unicodeName);
    const auto from = in (folder, "neu " + testing::unicodeName);
    const auto to = in (folder, "alt " + testing::unicodeName);

    REQUIRE (platform::writeFileToDisk (from, "new").empty());
    REQUIRE (platform::writeFileToDisk (to, "old text").empty());
    std::filesystem::last_write_time (from, std::filesystem::last_write_time (from) - std::chrono::hours (1));
    const auto stamp = project::FileStamp::of (from);

    REQUIRE (platform::replaceFile (from, to).empty());
    CHECK (project::FileStamp::of (to) == stamp);

    const auto moved = in (folder, "moved " + testing::unicodeName);
    REQUIRE (platform::moveFile (to, moved).empty());
    CHECK (project::FileStamp::of (moved) == stamp);

    // A folder, as kept saves and recovery copies are renamed.
    const auto inside = in (folder, "copy") / "project.json";
    std::filesystem::create_directories (inside.parent_path());
    REQUIRE (platform::writeFileToDisk (inside, "{}").empty());
    const auto insideStamp = project::FileStamp::of (inside);
    REQUIRE (platform::moveFile (inside.parent_path(), in (folder, "kept")).empty());
    CHECK (project::FileStamp::of (in (folder, "kept") / "project.json") == insideStamp);
}

TEST_CASE ("moveFile never moves a file over another")
{
    const testing::TemporaryFolder folder (testing::unicodeName);
    const auto from = in (folder, "a " + testing::unicodeName);
    const auto to = in (folder, "b " + testing::unicodeName);

    REQUIRE (platform::writeFileToDisk (from, "a").empty());

    SUBCASE ("a file is there")
    {
        REQUIRE (platform::writeFileToDisk (to, "b").empty());
        CHECK_FALSE (platform::moveFile (from, to).empty());
        CHECK (readTextFile (from) == "a");
        CHECK (readTextFile (to) == "b");
    }

    SUBCASE ("nothing is there")
    {
        CHECK (platform::moveFile (from, to).empty());
        CHECK_FALSE (std::filesystem::exists (from));
        CHECK (readTextFile (to) == "a");
    }
}

#ifdef _WIN32
TEST_CASE ("on Windows, replaceFile fails while another program has the file open without sharing deletes, and says why")
{
    const testing::TemporaryFolder folder (testing::unicodeName);
    const auto from = in (folder, "new");
    const auto to = in (folder, "held");

    REQUIRE (platform::writeFileToDisk (from, "new").empty());
    REQUIRE (platform::writeFileToDisk (to, "old").empty());

    // The C runtime opens files sharing reads and writes, but not deletes,
    // as some editors do.
    std::ifstream held (to, std::ios::binary);
    REQUIRE (held);

    const auto problem = platform::replaceFile (from, to);

    CHECK_FALSE (problem.empty());
    MESSAGE ("Windows says: ", problem);
    held.close();
    CHECK (readTextFile (to) == "old");
    CHECK (readTextFile (from) == "new");
}
#endif


//==============================================================================
// PR #4's review (2026-12-05), finding 2: renaming a folder just after its
// files were written was sometimes refused ("Access is denied") for a few
// milliseconds, which failed a recovery copy; a save's kept copy is named the
// same way, and saving replaces and deletes files too. Something outside
// Hocket holding a file a moment, as a virus scanner does, is now waited out
// for up to about half a second.
#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>

    #include <thread>

namespace
{
    // Another program holding a file for a while, without letting others
    // delete it (with `share` 0, without letting them open it at all), then
    // letting it go, on a thread of its own.
    class HeldFor
    {
    public:
        HeldFor (const std::filesystem::path& file, std::chrono::milliseconds time, DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE)
            : handle (CreateFileW (file.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr))
        {
            REQUIRE (handle != INVALID_HANDLE_VALUE);
            thread = std::thread ([this, time]
            {
                std::this_thread::sleep_for (time);
                CloseHandle (handle);
            });
        }

        ~HeldFor() { thread.join(); }

        HeldFor (const HeldFor&) = delete;
        HeldFor& operator= (const HeldFor&) = delete;

    private:
        HANDLE handle;
        std::thread thread;
    };

    using Clock = std::chrono::steady_clock;
    constexpr auto aMoment = std::chrono::milliseconds (150);
}

TEST_CASE ("review #2: moveFile renames a folder while another program holds a file in it for a moment" * doctest::should_fail())
{
    const testing::TemporaryFolder folder (testing::unicodeName);
    const auto writing = in (folder, "writing 2");
    const auto finished = in (folder, "2");
    std::filesystem::create_directories (writing / "clips");
    REQUIRE (platform::writeFileToDisk (writing / "clips" / "bass.notes", "@length 1bar\n").empty());

    {
        HeldFor scanned (writing / "clips" / "bass.notes", aMoment);
        CHECK (platform::moveFile (writing, finished).empty());
    }

    CHECK (readTextFile (finished / "clips" / "bass.notes") == "@length 1bar\n");
}

TEST_CASE ("review #2: replaceFile, writeFileToDisk and removeFile wait out another program holding the file for a moment"
           * doctest::should_fail())
{
    const testing::TemporaryFolder folder (testing::unicodeName);
    const auto from = in (folder, "new");
    const auto to = in (folder, "held " + testing::unicodeName);
    REQUIRE (platform::writeFileToDisk (from, "new").empty());
    REQUIRE (platform::writeFileToDisk (to, "old").empty());

    {
        HeldFor scanned (to, aMoment);
        CHECK (platform::replaceFile (from, to).empty());
    }

    CHECK (readTextFile (to) == "new");

    {
        HeldFor locked (to, aMoment, 0);
        CHECK (platform::writeFileToDisk (to, "newer").empty());
    }

    CHECK (readTextFile (to) == "newer");

    {
        HeldFor scanned (to, aMoment);
        CHECK (platform::removeFile (to).empty());
    }

    CHECK_FALSE (std::filesystem::exists (to));
    CHECK (platform::removeFile (to).empty()); // gone already
}

TEST_CASE ("review #2: a file held for longer fails as before, after about half a second; a move that can never work fails at once"
           * doctest::should_fail())
{
    const testing::TemporaryFolder folder (testing::unicodeName);
    const auto from = in (folder, "new");
    const auto to = in (folder, "held");
    REQUIRE (platform::writeFileToDisk (from, "new").empty());
    REQUIRE (platform::writeFileToDisk (to, "old").empty());

    {
        HeldFor editor (to, std::chrono::seconds (2));
        const auto start = Clock::now();
        const auto problem = platform::replaceFile (from, to);
        const auto took = Clock::now() - start;

        CHECK_FALSE (problem.empty());
        MESSAGE ("Windows says: ", problem, " after ", std::chrono::duration_cast<std::chrono::milliseconds> (took).count(), " ms");
        CHECK (took >= std::chrono::milliseconds (400));
        CHECK (took < std::chrono::milliseconds (1500));
    }

    CHECK (readTextFile (to) == "old");

    // Over a file that's there: refused at once, as it always will be.
    const auto start = Clock::now();
    CHECK_FALSE (platform::moveFile (from, to).empty());
    CHECK (Clock::now() - start < std::chrono::milliseconds (100));
}
#endif
