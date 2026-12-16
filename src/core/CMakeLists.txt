# hocket_core: the project model, file formats and command bus. No JUCE, so it
# builds fast and its tests don't need the engine.
add_library(hocket_core STATIC
    Durations.cpp
    Durations.h
    Paths.cpp
    Paths.h
    Quoting.cpp
    Quoting.h
    Suggestions.cpp
    Suggestions.h
    Utf8.cpp
    Utf8.h
    commands/Changes.h
    commands/ClipCommands.cpp
    commands/CommandBus.cpp
    commands/CommandBus.h
    commands/Commands.h
    commands/Edits.cpp
    commands/Edits.h
    commands/Planning.cpp
    commands/Planning.h
    commands/ProjectCommands.cpp
    commands/SongCommands.cpp
    commands/Storage.cpp
    commands/Storage.h
    commands/TrackCommands.cpp
    commands/Transport.h
    commands/TransportCommands.cpp
    commands/WatchedSaves.cpp
    commands/WatchedSaves.h
    kits/Kit.cpp
    kits/Kit.h
    kits/KitCatalog.cpp
    kits/KitCatalog.h
    kits/KitLoads.cpp
    kits/KitLoads.h
    kits/WavHeader.cpp
    kits/WavHeader.h
    notes/DrumMap.cpp
    notes/DrumMap.h
    notes/Notes.h
    notes/NotesParser.cpp
    notes/NotesSyntax.cpp
    notes/NotesSyntax.h
    notes/NotesPatch.cpp
    notes/NotesPatch.h
    notes/NotesWriter.cpp
    project/FileStamp.h
    project/JsonText.cpp
    project/JsonText.h
    project/Project.cpp
    project/Project.h
    project/ProjectReader.cpp
    project/ProjectWriter.cpp
    project/Rules.cpp
    project/Rules.h
    project/StrictJson.cpp
    project/StrictJson.h
    units/Units.cpp
    units/Units.h)

target_include_directories(hocket_core PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_compile_features(hocket_core PUBLIC cxx_std_20)
# Public: StrictJson.h's readJson, the one way Hocket reads JSON, returns nlohmann's values.
target_link_libraries(hocket_core PUBLIC nlohmann_json::nlohmann_json)

hocket_enable_warnings(hocket_core)
