# Device start tests: --play's device at its start (engine::openPlayDevice),
# through Tracktion's own device manager, with fake drivers and a settings file
# in a temporary folder. Each test makes its own Tracktion Engine, so they
# can't share the engine tests' program, which keeps one for the whole run.
add_executable(hocket_device_tests
    DeviceStartTestMain.cpp
    DeviceStartTests.cpp
    "${PROJECT_SOURCE_DIR}/tests/engine/FakeDrivers.h")

target_link_libraries(hocket_device_tests PRIVATE hocket_engine doctest::doctest)
target_include_directories(hocket_device_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests")

hocket_enable_warnings(hocket_device_tests)

add_test(NAME hocket_device_tests COMMAND hocket_device_tests)
