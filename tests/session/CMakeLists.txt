# Session tests: what hocket-headless --play and hocket.exe share, from the
# options to the end, with the token file, the lock, the recovery folder and
# the settings in temporary folders, and fake drivers. Never a real device.
# Ports from 46360.
add_executable(hocket_session_tests
    OpeningTests.cpp
    OptionsTests.cpp
    PlayingTests.cpp
    SessionTestMain.cpp
    SessionTesting.h)

target_link_libraries(hocket_session_tests PRIVATE hocket_session doctest::doctest)
target_include_directories(hocket_session_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests")

target_compile_definitions(hocket_session_tests PRIVATE
    HOCKET_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/examples"
    HOCKET_FIXTURES_DIR="${PROJECT_SOURCE_DIR}/tests/fixtures"
    HOCKET_KITS_DIR="${PROJECT_SOURCE_DIR}/assets/kits")

hocket_enable_warnings(hocket_session_tests)
hocket_long_paths(hocket_session_tests)

add_test(NAME hocket_session_tests COMMAND hocket_session_tests)

# About 30 s. With every core busy it can hang, not in Hocket's code: JUCE may
# kill a thread of Tracktion's as an Engine ends, and each case makes its own
# (docs/gotchas.md, "An Engine ending on a busy machine").
set_tests_properties(hocket_session_tests PROPERTIES TIMEOUT 300)
