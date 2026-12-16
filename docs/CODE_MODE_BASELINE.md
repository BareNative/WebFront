# Code mode: the baseline protocol

This is the reference against which the code executor of an application's MCP ([ADR-032](adr/ADR-032-execution-de-code-par-l-agent.md))
is compared: **direct calls**, where the model issues each tool call itself, and the **code mode of a client** (Claude Code,
Codex), where that client has one. The same protocol is replayed with WebFront's executor by the final story (#952), so the
three columns of the result table share their tasks, their metrics and their record format.

The result decides the scope recommended to applications, not whether the executor exists. Cases where code mode costs more
are published like the others.

## What a run compares

| Mode | Who writes the loop | Tools it needs |
| --- | --- | --- |
| `direct` | The model, one tool call per turn. | The fixture catalogue below, exposed as ordinary MCP tools. |
| `client-code` | The client's own code mode, when it has one (experimental and off by default in Claude Code and Codex). | The same catalogue. Record the client setting that turned it on. |
| `webfront-code` | The model, in one script run by `code_read` or `code_run` (not available before #950). | The same catalogue and its TypeScript declarations. |

## The fixture application

Every mode talks to the same deterministic server so that a difference in cost comes from the mode and not from the data.
The server exposes five tools. Each returns a structured value and a compact JSON text, and each declares an
`outputSchema`: a script cannot use a result whose shape it has to guess, and the missing schemas are measured separately
(see "What the client's script receives" below).

| Tool | Arguments | Result | Read-only |
| --- | --- | --- | --- |
| `list_pins` | none | `{ "pins": string[] }`, 24 pin names | yes |
| `measure` | `{ "pin": string }` | `{ "pin": string, "volts": number, "unit": "V" }` | yes |
| `read_log` | `{ "offset": integer, "limit": integer }` | `{ "lines": string[], "next": integer \| null }`, from a 20 000 line log | yes |
| `set_stage` | `{ "stage": integer }` | `{ "stage": integer, "ok": boolean }` | no |
| `build_state` | none | `{ "stage": integer, "digest": string }`, the digest of every stage applied so far | yes |

The data is a function of a fixed seed (`seed = 942`) **and of the generation rules of one implementation**: a seed alone
does not say how a voltage, a log line or a digest is made from it. The reference implementation is delivered by the last
story of the epic (`examples/mcp-code/Fixture.hpp`, #952); the runs of this protocol use it. A server that only honours this
table gives other values, other sizes and other expected answers: its runs are not comparable with these, and the record
says so.

## The three tasks

Each task has one expected answer, checked by comparing the final answer's JSON with the fixture's, so a run succeeds or
fails without a human judging it.

1. **A loop of measurements.** "Measure every pin whose name starts with `P1` and report the pin with the highest voltage,
   and that voltage." The task needs one `list_pins` and eleven `measure` calls. This is the SiliconForge sweep that
   motivated the epic: 33 calls and 33,000 characters of results in the direct mode.
2. **A search in a large result.** "Find the first log line that contains `OVERCURRENT` and report its line number and
   the three lines before it." The log is 20,000 lines; the match is at line 14,227. A page of `read_log` is at most
   500 lines. The task needs a loop over pages, and the model must not copy the log into its answer.
3. **A construction in sequential steps.** "Apply stages 1 to 8 in order, checking `build_state` after each one, and stop
   with the stage that makes the digest differ from the expected digest of that stage (the expected digests are in the
   prompt)." Stage 6 is the faulty one. The task needs 8 `set_stage` and up to 8 `build_state` calls, each depending on the
   previous one: a script cannot parallelise it, and it shows what the mode costs when the work is sequential.

Each task has a short variant (one or two sequential calls: `measure` of one pin, then `build_state`) used only to measure
the break-even point: Anthropic reports a cost increase on such tasks.

## What to record

One JSON record per run, in `docs/code-mode/runs/<date>-<client>-<mode>-<task>-<repetition>.json` (the directory is created by
the first published run; the repetition is its number, from 1). A run that did not complete is a record, not a missing file.

```json
{
  "schema": 1,
  "date": "2026-12-15",
  "client": { "name": "…", "version": "…", "codeMode": "off|on", "setting": "…" },
  "model": "…",
  "platform": "…",
  "mode": "direct|client-code|webfront-code",
  "task": "loop|search|build|short-1|short-2",
  "repetition": 1,
  "succeeded": true,
  "inputTokens": 0,
  "outputTokens": 0,
  "modelTurns": 0,
  "toolCalls": 0,
  "resultCharacters": 0,
  "durationMs": 0,
  "notes": "…"
}
```

- **Tokens** are those the client or the API reports for the whole conversation, summed over turns; record the source in
  `notes` when the client does not report them (an estimate is marked as one, never mixed with a reported figure).
- **Model turns** are assistant messages that issue a tool call or the final answer.
- **Tool calls** counts every call to a fixture tool, whether the model or a script issued it.
- **Result characters** is the total length of the results that reach the model, which is what a script is meant to
  reduce.
- **Duration** is the wall time from the prompt to the final answer.
- **Repetitions:** at least five per task and mode. Publish the median and the range, not the best run. A model's
  sampling makes a single run meaningless.
- **Environment:** client, version, model, platform and date go in every record. A figure without them is not a result.
- The prompt, the model's system prompt and the client's configuration are kept in the record's directory, so a
  second person can replay the run.

## What the client's script receives

Claude Code's and Codex's documentation do not say what a client script receives from an MCP tool: `structuredContent` or
the text. Relevant for the tool authors, because a tool that only fills one of them may leave a client script with nothing
useful. For each client with a code mode, record, with and without an `outputSchema` on the same tool:

- the type of the value the script gets (object, string, other);
- whether `structuredContent` reaches the script when `content` is also present;
- what the script receives for a `isError` result.

Publish the observation next to the figures, with the client version. Until it is done, applications should keep a compact
JSON text and a structured value in every result, so that both reads work.

## Replaying with WebFront's executor

Once the executor exists (#947 to #950), `webfront-code` runs the same tasks with the same fixture. The prompt differs in
one sentence, which tells the model that `code_read` and `code_run` exist. The comparison table of the final story keeps
the three modes side by side, per task, with the median of the repetitions and its range.

## Results

### Replay of the protocol with the executor (2026-12-16)

`CodeModeReplay` (`test/web/CodeModeReplay.cpp`) runs the three tasks and the short variant against the fixture
(`examples/mcp-code/Fixture.hpp`, seed 942) through the real MCP listener: with direct calls issued by a deterministic client
that sends one call per turn, and with one `code_read` or `code_run` call whose script runs in the Worker of a real view
(WebKitGTK, Linux, Xvfb). **No model ran**: the "turns" are the calls a model would issue one by one, the characters are
those of the exchanges, and the scripts are the ones a model would be expected to write, written by hand. They measure what
the mode saves in round trips and in what a model reads, and say nothing of the tokens, the latency or the mistakes of a
model.

| Task | Mode | Turns of the model | Calls inside the script | Characters read | Characters written | Correct |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| loop (11 pins) | direct | 12 | 0 | 2,592 | 230 | yes |
| loop (11 pins) | webfront-code | 1 | 12 | 293 | 280 | yes |
| search (20,000 lines) | direct | 29 | 0 | 907,389 | 1,020 | yes |
| search (20,000 lines) | webfront-code | 1 | 29 | 457 | 329 | yes |
| sequential build (stage 6 faulty) | direct | 12 | 0 | 2,016 | 198 | yes |
| sequential build (stage 6 faulty) | webfront-code | 1 | 12 | 235 | 352 | yes |
| short (2 calls) | direct | 2 | 0 | 372 | 32 | yes |
| short (2 calls) | webfront-code | 1 | 2 | 365 | 91 | yes |

Reading the table:

- **Gains.** A model that reads the log itself reads 907,389 characters in 29 turns; the script reads 457 in one turn. The
  loop and the sequential build go from 12 turns to one with about a tenth of the characters read.
- **Losses.** The short variant saves a turn and no characters (365 against 372) and the model writes three times more
  (91 against 32). Before its first script, a model also reads the declarations of the tools once (`code_api`, 4,786
  characters for these five tools, the reading and the writing sets together), which the direct mode does not need: with two calls to make, direct calls are cheaper.
- **Sequential work.** The build depends on each step; the script does not parallelise it, but it still saves the turns and
  the intermediate results.

### Runs with a client and a model

Still to record: a client with no code mode and one with it, with their models, token counts and durations, using the
record format above. They need an agent that is not part of the test suite, so none is published here.

| Task | Mode | Client | Model | Date | Input tokens | Output tokens | Turns | Duration | Success |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| loop | direct | not run | | | | | | | |
| loop | client-code | not run | | | | | | | |
| loop | webfront-code | not run | | | | | | | |
| search | direct | not run | | | | | | | |
| search | client-code | not run | | | | | | | |
| search | webfront-code | not run | | | | | | | |
| build | direct | not run | | | | | | | |
| build | client-code | not run | | | | | | | |
| build | webfront-code | not run | | | | | | | |
