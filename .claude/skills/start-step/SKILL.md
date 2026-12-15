---
name: start-step
description: Start a step of the current milestone the way Lee and Claude work. Plan first, flag the risky parts, build in tested parts, and leave each report in PROGRESS.md.
argument-hint: "[step; the next one in PROGRESS.md if left out]"
disable-model-invocation: true
---

Start a step. **Which step, and anything Lee added:** $ARGUMENTS

If nothing above names a step, take the next one in PROGRESS.md. If the milestone it belongs to has no steps planned yet, plan those with Lee first (CLAUDE.md, Current phase), and stop there.

## 1. Read
PROGRESS.md, the SPEC.md sections the step touches, and the parts of `docs/gotchas.md` for its areas.

## 2. Plan before building
Give Lee a plan with:
- **The build order**, in parts that each end in a commit.
- **Lee's decisions:** anything that changes the file format, a SPEC.md decision, what the tools offer, or how Hocket sounds or behaves for the person using it. Give your recommendation with each.
- **Your own choices**, briefly, so Lee can overrule one.
- **Which parts are risky.** Risky means the audio thread (code on it or feeding it), saving and files, the file format, and the API and its MCP tools. Everything else is routine, test clients of the API like `hocket-stress` and the acceptance scripts included.

Write the plan into PROGRESS.md as proposed, commit and push it, then stop for Lee's answer.

## 3. Build, part by part
- Write a test first wherever there is behaviour to pin down. A fix's test fails before the fix.
- A new kind of change to the Edit gets a real-time stress test.
- Commit and push after each part, with PROGRESS.md updated.
- After a **risky** part, stop with its report. **Routine** parts carry on without waiting.
- When you need Lee, ask once, with your recommendation.
- Sound and devices: only what CLAUDE.md allows without asking.

## 4. Leave the report in PROGRESS.md
Chat Claude reads it from the repository, so Lee doesn't have to paste it. After each risky part, and at the end of the step, the step's record gets:
- what was built, in a few lines;
- **For Lee to check:** choices you made that Lee may want to change, anything that surprised you, and anything left undone;
- the tests' results, and the acceptance run's if it ran;
- what needs Lee at the desk: listening, or a device.

Commit and push. Then tell Lee in two or three lines that it's in, and what Lee needs to decide.

## 5. Finish the step
- Run the full suite. Run the silent acceptance run too if the step touched `--play`, the engine, the API, `hocket-mcp` or the scripts (and don't build while it runs).
- If the tools or the API changed, install `hocket-mcp` again (CLAUDE.md).
- If the step had risky parts, give Lee the commit range to run `/cold-review` on before the step is called done.
- PROGRESS.md says what is next, and holds anything a fresh session would otherwise have to rediscover.
