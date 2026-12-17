# Dependencies

Hocket is AGPL-3.0. Every dependency must be AGPLv3-compatible (see CLAUDE.md). Add a row here in the same change that adds a dependency.

All source dependencies are git submodules under `external/`, each pinned to an exact commit. Clone with `git submodule update --init` (**not** `--recursive`; see the JUCE note below). On Windows, clones deeper than about 95 characters hit the 260-character path limit on a few JUCE files under `extras/` (not part of the build); `git config --global core.longpaths true` fixes it.

| Dependency | Pin | License | Used by |
|---|---|---|---|
| [JUCE](https://github.com/juce-framework/JUCE) | `7ff644f65d7daa1428c34b9738ebb5c449dc9172` (develop, after 9.0.4) | AGPLv3 | engine, app |
| [Tracktion Engine](https://github.com/Tracktion/tracktion_engine), from [Hocket's fork](https://github.com/pastaplsok/tracktion_engine) | `3221c531cf6a48a2f0b57d7d25cbd70df9c0f515`: upstream develop at `a5e44996f5f` (3.5.0) plus one fix (below) | GPLv3 (the fork is public) | engine |
| [IXWebSocket](https://github.com/machinezone/IXWebSocket), from [Hocket's fork](https://github.com/pastaplsok/IXWebSocket) | `ac82be30102366508bc756c2fa8ca86fd6240e12`: upstream `v12.1.0` (`bf7ad53c`) plus one fix (below) | BSD-3-Clause (the fork is public) | API server and client (hocket-mcp, hocket-stress) |
| [nlohmann/json](https://github.com/nlohmann/json) | `v3.12.0` | MIT | core, API, MCP bridge, stress client |
| [doctest](https://github.com/doctest/doctest) | `v2.5.3` | MIT | tests |

**JUCE pin.** JUCE is our own top-level submodule, pinned to the same commit Tracktion Engine's `modules/juce` submodule points at. We don't use Tracktion's nested submodule because its URL is SSH-only (`git@github.com:`), which fails for anyone without GitHub SSH keys. CMake warns at configure time if the two pins drift apart; when updating Tracktion, move JUCE to Tracktion's new pin in the same change.

**Tools, not built or linked:** regenerating the bundled electronic drum kit (`tools/kits/make-electronic-kit.py`) needs Python 3 and [numpy](https://numpy.org) (BSD-3-Clause), version 2.4.6 when the kit was made. Nothing else needs either: the kit's files are committed.

## Bundled drum kits

Each kit's source and license, and its size in the repository (SPEC §8.4). Every one is in `assets/kits/<name>/`, which the build copies to `kits\` next to the programs.

| Kit | Source | License | Size |
|---|---|---|---|
| `electronic` | Synthesized by Hocket's own generator, `tools/kits/make-electronic-kit.py`, from oscillators and noise; nothing is sampled from a recording. 23 pieces, 44.1 kHz, 16-bit, mono. Not final until Lee says so (SPEC §8.4). | CC0 1.0 (`assets/kits/electronic/LICENSE.txt`) | 1.14 MB of WAVs, 13.0 s of audio |

## Tracktion Engine: Hocket's fork, and two workarounds

**The fork.** The submodule comes from Hocket's fork, `pastaplsok/tracktion_engine`, branch `bugfix/graph_rebuild_skips_audio_block`: upstream `develop` at `a5e44996f5f`, plus one commit, "Graph: Fixed graph rebuilds making the audio thread skip a block". Without it, a clip rewritten during playback now and then plays a 5.8 ms block of silence, heard as a click (PROGRESS.md, Loose ends: dropped blocks).
- The fork is kept long-term. The fix hasn't been reported or offered upstream, by Lee's decision (PROGRESS.md: Known upstream issues).
- The fork is public, so the modified Tracktion source is available to anyone who gets Hocket, as the GPL requires. The GPL doesn't require sending the change upstream.

**Two workarounds in Hocket's own code**, for Tracktion bugs that aren't fixed upstream either:
- **The first MIDI scan:** `--play` runs Tracktion's first MIDI device scan itself before it starts playing (`src/app/Main.cpp`). Otherwise the scan lands 4 s after startup and stops playback.
- **MIDI clips don't use Tracktion's proxy sequence:** `EditSync` calls `setUsesProxy (false)` on each clip (`src/engine/EditSync.cpp`). With the proxy, clips play through `MidiNode`, which leaves notes stuck when a rewrite changes a sounding note.

### Updating Tracktion
Moving to a newer upstream Tracktion (the 3.5.0 tag when it exists, or later), in one change:
1. **The dropped-block fix: did upstream fix it on its own?** In `modules/tracktion_graph/tracktion_graph/tracktion_LockFreeMultiThreadedNodePlayer.cpp`, check whether `createThreads()` still takes `processMutex` unconditionally, and `prepareToPlay (node, oldGraph, ...)` still calls it for every new graph.
   - **Fixed upstream:** point the submodule back at upstream. Set the URL in `.gitmodules` to `https://github.com/Tracktion/tracktion_engine.git`, run `git submodule sync`, and pin the new upstream commit.
   - **Not fixed:** in the fork, rebase the one commit onto the new upstream commit. Push it as a new branch named after that version, and pin it. Leave the old branch in place, so older Hocket commits can still fetch their pin.
   - **If the rebase conflicts,** keep the fix's shape: `createThreads()` takes `processMutex` only when there are threads to create. Don't take the `createThreads()` call out of `prepareToPlay` instead. `numThreadsToUse` starts at the core count minus one, so a `setNumThreads` with that value returns early, and that call is what starts the pool's threads.
2. **The first MIDI scan: still needed?** In `tracktion_DeviceManager.cpp`, check whether `DeviceManager::initialise()` still calls `rescanMidiDeviceList()` (which starts a 5 ms timer) and then `restartMidiCheckTimer()`, which replaces it with the 4 s rescan timer. Keep the early scan in `--play` until upstream changes that order, or does the first scan straight away.
3. **The proxy: still needed?** In `tracktion_MidiNode.cpp`, check whether `MidiNode::prepareToPlay()` now takes over the old node's sounding notes, and ends the ones the new sequence doesn't have, the way `LoopingMidiNode` does. Keep `setUsesProxy (false)` until it does. To confirm once it might: take the call out, and run the stress test "rewrites that change the notes leave none of them stuck". It fails if notes are left on.
4. **libsamplerate: still reachable the same way?** Hocket converts drum kits' samples to the device's rate with the libsamplerate Tracktion bundles (`src/engine/kits/SampleRateConversion.cpp`), by including `modules/3rd_party/libsamplerate/samplerate.h` inside `namespace tracktion::src`. That works because `tracktion_engine_playback.cpp` compiles libsamplerate's C files as C++ inside that namespace, with `ENABLE_SINC_BEST_CONVERTER` defined, and the header includes nothing itself. Check all three still hold. If one doesn't, the build fails to compile or link, or `SRC_SINC_BEST_QUALITY` is refused at run time; the engine tests' "sample rates" cases check the converter's quality either way.
5. **Notes struck part-way, and graphs built over graphs that haven't played: still worked round?** (bug sweep area 2, 2026-11-25; SPEC §3.3). In `tracktion_LoopingMidiNode.cpp`, a node with no node of its ID in the graph it replaces sets `shouldCreateMessagesForTime`, so it strikes the notes sounding where the playhead is, as a jump does; and `LockFreeMultiThreadedNodePlayer::setNode` builds each graph against `lastGraphPosted`, played or not, so one-time work (a `LoopingMidiNode`'s note-offs for notes a sequence change took away, a `CombiningNode`'s `queueNoteOffsForClipsNoLongerPresent`) is lost when a graph is built over one that hasn't played. `EditSync` holds back the notes that would be struck part-way until a block has played, and empties a clip before taking it out. If upstream changes either, the live tests in `tests/engine/BugSweepTests.cpp` and `LiveStructureTests.cpp` say whether the workaround still does its job, or is still needed.
6. **The gate and the cut-short clip: still worked round, and still needed?** (PR #2 and its review, 2026-11-27 and 2026-12-04; SPEC §3.3). Re-check each Tracktion behaviour the sync layer works round:
   - **A graph built over one that hasn't played loses that one's one-time work** (step 5). `EditSync`'s gate has Tracktion build during playback only once the last graph has played a block, which it reads from the playhead's reference range (`lastBuildHasPlayed`). Check that each part of a block still sets the reference range, then reads a jump, then takes the newest graph (`TracktionNodePlayer::processSubRange`, `ProcessState::update`, `LockFreeMultiThreadedNodePlayer::process`), so a range starting past the next part's start still means a graph posted before has played.
   - **A track runs a clip's player only until 8 beats past the clip's end** (`CombiningNode`'s `decayTimeAllowance`, and its `process`, which runs only the clips whose range, so extended, overlaps the block). `syncClip` makes a clip cut short behind the playhead anew (`cutBehindPlayhead`), so its old player ends its note. If upstream runs a player that has notes sounding whatever its range, that may no longer be needed.
   - **A jump sends every plugin all-notes-off** (`PluginNode`, from `didPlayheadJump`). The gate lets a seek, a play or a wrap build over a graph that hasn't played because of it. If upstream drops it, the gate must wait at jumps too.
   - **Then run, against the new version,** the mixed-batch sequences ("sync: random batches of commands inside one audio block", `StructureSyncTests.cpp`), the random sequences during playback, which check for stuck notes (`StuckNotes`, `checkNoneStuck`), and the review's tests in `BugSweepTests.cpp` ("review"). To see whether the gate is still needed: in a copy of `EditSync.cpp` built outside the repo, have `lastBuildHasPlayed` always return true (docs/gotchas.md, "Throwaway tests"); while upstream builds over unplayed graphs as it does now, the mixed batches and the stress test "bursts of changes inside one audio block" leave notes on.
7. **JUCE:** move `external/JUCE` to the new Tracktion's `modules/juce` pin (the JUCE pin note, above).
8. **Check:** run the whole test suite. The engine stress tests fail on a dropped block or a stuck note. Then run `Run-Acceptance.ps1`, with `-FreshClone` if the submodule URL changed. Update this file and PROGRESS.md.

## IXWebSocket: Hocket's fork

**The fork.** The submodule comes from Hocket's fork, `pastaplsok/IXWebSocket`, branch `hocket-v12.1.0`: upstream's `v12.1.0` (`bf7ad53c`), plus one commit, "Guard the message callback: set on one thread, called on another". Without it, the API server could end Hocket with `std::terminate` as it stops: `WebSocketServer::stop()` closes each connection from the stopping thread while a connection's own thread, its client gone, empties the message callback that the close then calls (`std::bad_function_call`, out of `api::Server::~Server`). Found by step 11's final runs, as an intermittent crash of `hocket_api_tests` (`docs/history/milestone-1.md`, step 11, "The final runs"); `tests/api/SweepReviewTests.cpp`, "the server stopped just as its connections end, 200 times", crashes within a few rounds without it.
- The fix: `WebSocket::_onMessageCallback` has a mutex of its own. `setOnMessageCallback` and `isOnMessageCallbackRegistered` take it, and every call goes through `invokeOnMessageCallback`, which copies the callback under the lock and calls the copy with the lock released, skipping an empty one. That lock is the fork's own; IXWebSocket still delivers a Close inside its transport's lock (`WebSocketTransport::setReadyState`), so a callback must only post, and never close or send on its own socket, which would take that lock again (the cold review of the fix, 2026-12-17: `std::system_error` on MSVC, a deadlock with a mutex that doesn't check). Hocket's callback (`src/api/Server.cpp`) only posts.
- Upstream's `master` didn't have a fix when the fork was made (2026-12-17, at `270cd209`, after v13.0.0).
- The fork is kept long-term, public, and nothing is sent upstream, as with Tracktion's fork (Lee, 2026-12-17; PROGRESS.md: Known upstream issues). BSD-3-Clause asks nothing more of a modified copy than its notice, which the fork keeps.

### Updating IXWebSocket
1. **The callback: did upstream fix it on its own?** In `ixwebsocket/IXWebSocket.cpp`, check whether `_onMessageCallback` is still set (`setOnMessageCallback`) and called (the close callback set in `WebSocket`'s constructor, among others) with nothing guarding it, and whether `WebSocketServer::handleUpgrade` (`IXWebSocketServer.cpp`) still empties it as a connection ends.
   - **Fixed upstream:** point the submodule back at upstream. Set the URL in `.gitmodules` to `https://github.com/machinezone/IXWebSocket.git`, run `git submodule sync`, and pin the new upstream commit.
   - **Not fixed:** in the fork, rebase the one commit onto the new upstream version, push it as a new branch named after it (`hocket-v13.0.0`, say), and pin that. Leave the old branch in place, so older Hocket commits can still fetch their pin. Keep the fix's shape if the rebase conflicts: every call through a copy taken under the lock, never made with it held, an empty one skipped.
2. **Check:** run the whole test suite, with "the server stopped just as its connections end" among the API tests, then `Run-Acceptance.ps1`, with `-FreshClone` if the submodule URL changed. Update this file and PROGRESS.md.

## Bundled inside Tracktion Engine

Tracktion Engine's README lists these bundled libraries (mostly under `modules/3rd_party`). All are permissive:

| Library | License |
|---|---|
| rpmalloc | Public domain |
| moodycamel::ConcurrentQueue | Simplified BSD / BSL-1.0 |
| choc | ISC |
| crill | BSL-1.0 |
| expected (TartanLlama) | CC0-1.0 |
| libsamplerate | BSD-2-Clause (also used by Hocket directly, for drum kits' samples: "Updating Tracktion", step 4) |
| rigtorp/MPMCQueue | MIT |
| magic_enum | MIT |
| farbot | MIT |
| doctest | MIT |

Also in `modules/tracktion_engine/3rd_party`, not in the README list:

| Library | License | Notes |
|---|---|---|
| airwindows | MIT (upstream repo) | The vendored files carry only a copyright line, no license text. |
| signalsmith-stretch | MIT | Off unless `TRACKTION_ENABLE_TIMESTRETCH_SIGNALSMITH=1`. |
| SoundTouch | LGPL-2.1-or-later | Off unless `TRACKTION_ENABLE_TIMESTRETCH_SOUNDTOUCH=1`. |

## Bundled inside JUCE

| Component | License | Used for |
|---|---|---|
| Steinberg ASIO SDK headers (`modules/juce_audio_devices/native/asio`) | Dual: Steinberg ASIO License or GPLv3 — Hocket uses it under **GPLv3** | ASIO device support (`JUCE_ASIO=1`) |

No separate ASIO SDK download is needed.
