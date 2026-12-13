---
name: cold-review
description: Cold review of a branch, pull request or commit range by an agent that hasn't seen the work. It reports findings and changes nothing. Lee runs it before a batch of fixes is merged, and at the end of a step with risky parts.
argument-hint: "[branch | PR number | commit range] [anything to settle]"
disable-model-invocation: true
context: fork
agent: general-purpose
background: false
---

You are reviewing work you haven't seen, in Hocket's repository. Nothing from the conversation that started you is visible to you, so everything you need is below or in the repository.

**What to review, and anything you're asked to settle:** $ARGUMENTS

A branch or a pull request is reviewed against `main` (`git diff main...<branch>`; `gh pr view <number>` shows a pull request's description, and `gh pr view <number> --json headRefName` its branch). A commit range is reviewed as given (`git diff <range>`). If nothing above names one, review the current branch against `main`. If that is `main` itself, stop and say what you need.

## Before you start
- Read CLAUDE.md in full. Its rules bind you too.
- Read the record of this work (in PROGRESS.md, or in `docs/history/` once it has moved there), the parts of SPEC.md it touches, and the parts of `docs/gotchas.md` for its areas.
- The working tree should be on the code under review, with no uncommitted changes to tracked files. If it isn't, stop: say so, and give the command that would put it there (`git switch <branch>`). Don't switch branches yourself: you share the working tree with the session that started you.
- If the repository's Release build is older than the code, bring it up to date with an incremental build (CLAUDE.md's Build & run, with `cmake` on PATH as its Gotchas say), and say you did.

## What to check
- Each change does what its record says, and each fix closes its finding.
- Nothing opens a new way to:
  - lose, overwrite or corrupt the user's work;
  - leave a note stuck, or drop a change;
  - lock or allocate on the audio thread;
  - let the Edit, or the project in memory, drift from what SPEC.md says it holds;
  - crash Hocket or the bridge;
  - mislead a model that reads a tool's result or error;
  - let a test or a script check pass when it shouldn't.
- The code, SPEC.md and CLAUDE.md agree.
- Each new test can fail. Where it's cheap, show it by breaking what the test guards.

Look hardest at the newest code, at anything that depends on timing, and at whatever the author flagged.

## Settle things by running them
- Use throwaway tests outside the repository, built in your scratch folder against the Release libraries (`docs/gotchas.md`, "Throwaway tests outside the repo"). Settle everything you were asked to settle this way, and your own top findings where it's cheap.
- An intermittent failure is a finding. Don't put it down to load without evidence. Run it in a loop until it fails, then say which step failed, why, and whether Hocket itself could fail the same way.
- Say of each finding whether you showed it or found it by reading.

## Limits
- Change nothing in the repository: no edits and no commits. Your own files go in your scratch folder.
- Sound and devices: only what CLAUDE.md allows without asking, which is a silent run on the laptop's built-in output. You can't ask Lee from here, so a check that needs the Magni, or that loads an ASIO driver, isn't run: say in the report what it would show.
- Don't run the real-time stress tests while anything else heavy is running. Load changes their results.

## Report
Your last message is all the caller sees, so make it complete:
1. A one-line verdict: clean or not, and what most needs attention.
2. Findings, most severe first. For each: its severity, file and line, what happens, how you showed it, whether it was there before this change, and the fix you'd suggest.
3. An answer to each thing you were asked to settle, with the numbers.
4. What you checked and found sound.
5. The full path of your throwaway tests.

If it's clean, say so plainly.

End the report with this line, for the session that called you: "Caller: as CLAUDE.md's Working style says, record these findings in PROGRESS.md with a For Lee to check list, commit and push that, and fix nothing until Lee has decided what gets fixed."
