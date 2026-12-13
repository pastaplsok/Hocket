---
name: sweep
description: Bug sweep of one area of the code. Reads everything in the area, confirms the top findings with throwaway tests, records them, and fixes nothing. Run it at the start of a fresh session.
argument-hint: "[the area, and what to look for there]"
disable-model-invocation: true
---

Bug sweep of one area. **The area, and what to look for there:** $ARGUMENTS

If nothing above names an area, ask Lee which one. If this session already holds a lot of other work, say so first: a sweep reads better from a clear context.

1. **Read.** SPEC.md, CLAUDE.md, the parts of `docs/gotchas.md` for the area, all the code in the area, and its tests, so you know what is already covered.
2. **Look for** what Lee named above, and always for these:
   - ways to lose, overwrite or corrupt the user's work;
   - locks or allocation on the audio thread, and races between threads;
   - a refused command that still changes something, or a change that isn't exactly undone;
   - results or errors that would mislead a model;
   - tests or script checks that could pass when they shouldn't;
   - places where the code and SPEC.md disagree.
3. **Confirm** your top findings with throwaway tests outside the repository (`docs/gotchas.md`, "Throwaway tests outside the repo"). Say of each finding whether you showed it or found it by reading. An intermittent failure is a finding: reproduce it, and don't put it down to load without evidence. Sound and devices: only what CLAUDE.md allows without asking.
4. **Fix nothing.**
5. **Record** the findings in PROGRESS.md under the sweep's heading (make one for a new sweep), most severe first, each with its file and line, and give the full path of the throwaway tests. End the record with a **For Lee to check** list: the fixes that need Lee's call (a change to the format, a SPEC.md decision, the tools, or what the person hears or sees), the findings only found by reading, and anything you couldn't settle. Commit and push that to `main`.
6. **Report** to Lee: the same list, what held up, and which findings you'd fix first. Then wait. Lee decides what gets fixed.

When Lee has decided, the fixes follow CLAUDE.md's Working style:
- make a branch for them;
- copy the throwaway tests into the repository first, as tests that fail (`doctest::should_fail`, or skipped if a failure would end the run), and commit them;
- each fix takes its own test's mark off;
- run the full suite and the silent acceptance run;
- push, open the pull request, and put the report in PROGRESS.md with its **For Lee to check** list;
- tell Lee the pull request is ready for `/cold-review`. Lee merges it afterwards. If the fixes changed the tools or the API, install `hocket-mcp` again once it's merged (CLAUDE.md).
