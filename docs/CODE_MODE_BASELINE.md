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

No run has been published yet. The first series is recorded by this story's follow-up and is not part of the commit that
introduces the protocol: a protocol without runs is stated as such, not filled with estimates.

| Task | Mode | Client | Model | Date | Input tokens | Output tokens | Turns | Duration | Success |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| loop | direct | not run | | | | | | | |
| loop | client-code | not run | | | | | | | |
| search | direct | not run | | | | | | | |
| search | client-code | not run | | | | | | | |
| build | direct | not run | | | | | | | |
| build | client-code | not run | | | | | | | |
