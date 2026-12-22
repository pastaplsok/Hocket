# hocket_session: a session on a project, from its options to its end, for
# every program that plays one: hocket-headless --play, and hocket.exe
# (Milestone 2). It never prints, asks, exits or stops the message loop: the
# program using it decides how things are said and asked.
add_library(hocket_session STATIC
    ApiService.cpp
    ApiService.h
    AudioOutput.cpp
    AudioOutput.h
    Instance.cpp
    Instance.h
    Line.h
    LiveProject.cpp
    LiveProject.h
    OpenedProject.cpp
    OpenedProject.h
    Options.cpp
    Options.h
    Playback.cpp
    Playback.h
    Upkeep.cpp
    Upkeep.h)

target_link_libraries(hocket_session
    PUBLIC
        hocket_api
        hocket_core
        hocket_engine
        hocket_platform
        hocket_storage)

hocket_enable_warnings(hocket_session)
