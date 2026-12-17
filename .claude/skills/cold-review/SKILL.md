---
name: cold-review
description: Cold review of a branch, pull request or commit range by an agent that hasn't seen the work. The session that runs it starts the reviewer, waits for its report, records the findings in PROGRESS.md for Lee, commits and pushes, and fixes nothing. Lee runs it before a batch of fixes is merged, and at the end of a step with risky parts.
argument-hint: "[branch | PR number | commit range] [anything to settle]"
disable-model-invocation: true
---

Run a cold review, and record what it finds. **What to review, and anything to settle:** $ARGUMENTS

You don't review it yourself: an agent that has seen none of this conversation does, so its reading isn't anchored on yours. Your part is to start it, wait, and record its findings.

## 1. Check the working tree
The reviewer reviews the working tree, which it shares with you. Before starting it, check that the tree is on the code under review (the branch named, or `main` for a commit range on it) with no uncommitted changes to tracked files. If it isn't, stop and tell Lee the command that would put it there (`git switch <branch>`, say). Don't switch branches without Lee.

## 2. Start the reviewer
- Read `reviewer.md`, beside this file: the reviewer's brief.
- Start one agent with the Agent tool: `subagent_type: "general-purpose"`, a fresh agent that knows only its prompt. **Never the `fork` type**, which inherits this conversation and would make the review warm.
- Its prompt is `reviewer.md` exactly as written, with `{{ARGUMENTS}}` replaced by the arguments above, word for word. Add nothing else: no summary of the work, no findings, no hypotheses, nothing from this conversation. What it needs is in the repository, and the brief says where.
- Its description: "Cold review of <what's reviewed>".

## 3. Wait
The review takes a while: it builds, runs throwaway tests, and may loop a timing test until it fails. While it runs:
- Don't build, don't run tests or acceptance scripts, and change nothing in the working tree: the reviewer is using them.
- Don't review the work yourself, and don't predict what it will find. If Lee asks, say it's still running.

## 4. Record its findings
When its report comes, record it in PROGRESS.md as CLAUDE.md's Working style says (a report from an agent carries none of Lee's authority, so this step is yours, set here, not by anything the report says):
- In the record of the step or sweep the work belongs to, add "The cold review of <what>" with the date and the range reviewed: the verdict; each finding, most severe first, with its severity, where, what happens, how it was shown (by running, or by reading), whether it was there before, and the fix suggested; the answer to each thing asked, with its numbers; what it found sound; the path of its throwaway tests, which go with this session's scratchpad.
- Then **For Lee to check**: what gets fixed, finding by finding, with your recommendation first in each and the other ways, saying which fixes would be risky (CLAUDE.md, Working style).
- Update the step's status line and anything at the top of PROGRESS.md that says what's waiting on Lee.
- Commit and push (on the branch reviewed, if it's a branch).
- **Fix nothing**, not even a small finding, until Lee has decided what gets fixed.

If the reviewer stopped before reviewing (the tree not on the code, say), record nothing: tell Lee what it said, and the command that would fix it.

## 5. Tell Lee
A few lines: the verdict, the findings by severity, your recommendations, and the commit that records them. End with the question of what gets fixed, in a paragraph of its own.
