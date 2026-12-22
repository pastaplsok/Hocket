# Session tests: what hocket-headless --play and hocket.exe share, from the
# options to the end, with the token file, the lock, the recovery folder and
# the settings in temporary folders. Never a real device.
add_executable(hocket_session_tests
    OpeningTests.cpp
    OptionsTests.cpp
    SessionTestMain.cpp
    SessionTesting.h)

target_link_libraries(hocket_session_tests PRIVATE hocket_session doctest::doctest)
target_include_directories(hocket_session_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests")

target_compile_definitions(hocket_session_tests PRIVATE
    HOCKET_FIXTURES_DIR="${PROJECT_SOURCE_DIR}/tests/fixtures"
    HOCKET_KITS_DIR="${PROJECT_SOURCE_DIR}/assets/kits")

hocket_enable_warnings(hocket_session_tests)
hocket_long_paths(hocket_session_tests)

add_test(NAME hocket_session_tests COMMAND hocket_session_tests)
