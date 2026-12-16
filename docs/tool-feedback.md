# Tool feedback: building the Milestone 1 demo song

Kept by the session that built `examples/m1-demo` (step 11, part 5, 2026-12-15), as it worked, through the `hocket` MCP tools while Lee listened. It learned the tools only from their descriptions, results and errors. Used to revise the tool set in part 6.

Each item: what happened, and what would have helped.

## Calls that failed, and why

- **None.** About 60 calls (`get_project_overview`, `set_song`, `add_track`, `add_clip`, `write_clip`, `move_clip`, `set_track`, `transport`, `save`, transactions), and none was refused or failed. `read_clip`, `patch_clip`, `history`, `undo` and `redo` weren't needed: each part was written whole, and changed whole once (the bass).
- **Worked, though the descriptions left it open:**
  - Lengths of a whole note or more (`3/2`, `2/1`, and `5/16`, `7/16`). `write_clip`'s examples stop at `3/16`, so it took a try to know.
  - Two lines at one position with different velocities (`1.1 kick ... v120` and `1.1 hat-closed ... v55`). The description shows only a chord, `[kick hat-closed]`, which has one velocity for all its notes.

## Things that took too many steps

- **Laying out sections.** Turning one 8-bar loop of four parts into a 64-bar song took 4 `move_clip`s and 17 `add_clip`s (mostly `linked_to`), in four transactions. A section is the same thing across tracks: "repeat bars 17 to 33 at 41.1, linked", or `add_clip` taking several starts for one `linked_to`, would have made each section one call.
- **The overview, once the song has sections.** Every linked clip repeats its whole "linked with" list, so the chords track's 8 clips list each other 8 times over. Grouping a track's clips by file ("clips/chords.notes: 9.1, 17.1, 25.1, 41.1, 49.1") would be shorter and show the song's shape at a glance.
- **The canonical-form notice on every write.** Each `add_clip` and `write_clip` with notes said "changed spacing (columns are fixed-width); changed blank lines (one after @length and between bars); added the final newline", which is true of any hand-written text. Only "sorted the lines by position" (once) said something about the notes. Leaving out the layout changes, or saying them once a session, would make a real change stand out.

## Tools or result details wanted but missing

- **A kit's piece names before a track uses it.** The overview lists only "electronic (bundled, 23 pieces)" until a track plays it; the names (kick, snare, maracas...) came only after `add_track`. Choosing a kit, or writing a beat before adding the track, needs them.
- **The peak level of the part just added.** `transport` gives the peak "since play last started": after adding chords to a beat it's the louder of the two, not what the chords added. Stopping and playing again would reset it, but the user is listening. Wanted: the peak over the last pass, or the last few seconds, or per track.
- **What the synth's default patch sounds like** (its waveform, its envelope's attack and release). Writing chord lengths and pushes is guesswork without it: does a 3/2 chord hold at full level, or fade? `add_track`'s result says only "a hocket:synth".
- **A kit piece's pitch and decay.** Lee heard the low bass warble against the kick. Knowing the kick's fundamental and how long it rings would have let the bass be written around it first time (which octave, how far after the kick to start). The overview gives only the pieces' names.
- **Section names, or markers.** Nothing in the project says bars 33 to 40 are "the breakdown"; it's only in the transaction names. Markers would let the user and Claude talk about "the breakdown" and seek or loop to it by name.
- **Something to listen with.** Every judgment of sound (the warble, the balance, whether the lead sits above the chords) was Lee's. Per-track levels, or a rough analysis (which tracks share a frequency band, and when), would let Claude catch some of it before asking. Milestone 8's analysis may be the place.

## Wording that made the session hesitate

- **`save`: "Save when the user asks you to."** Part 5's brief asked for saves at points worth keeping; the session saved on the brief's say-so, but the description reads as "only when asked". If saving at agreed points is fine, the description could say "when the user asks, or at points the user has agreed are worth keeping".

## Times the session wanted to read SPEC.md or the source

- **None for the tools.** The descriptions, results and errors were enough for everything the song needed.
- Noted for honesty: reading part 5's brief in PROGRESS.md, the read ran on into the first lines of "What exists" (`src/core`: the `.notes` model, drum maps, units, the command bus). Nothing there says how to call a tool, and nothing from it was used.

## What became of it

Decided with Lee on 2026-12-15 (step 11, part 6). Changed now, in the tools:

- **`save`'s wording:** "Save when the user asks you to, or at points the user has agreed are worth keeping."
- **`write_clip`'s description** gives lengths of a whole note or more (`1/1`, `3/2`, `2/1`), and two lines at one position with different velocities (`1.1 kick 1/16 v120` and `1.1 hat-closed 1/16 v55`).
- **The canonical-form notice** lists only changes to the notes' lines (rewritten, added, dropped, sorted). When only the layout differs it says so in a clause: "Stored as you sent it, apart from layout (spacing, blank lines, line endings)."
- **The overview** shows clips linked by a file as one line for the file, with each clip's ID and start, in the place of the first.
- And, from the session's record rather than this note: **`--play`'s exit report** says how long it ran.

To plan with the milestone that owns each (PROGRESS.md, Loose ends; SPEC §10.1):

- **Milestone 2:** copying a section in one call, and markers.
- **Milestone 4:** a kit's piece names before a track uses it; what the synth patch and a kit's pieces sound like.
- **Milestone 5:** levels per track, or over the last pass.
- **Milestone 8:** something to listen with.
