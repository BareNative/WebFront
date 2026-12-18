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
| loop (11 pins) | webfront-code | 1 | 12 | 293 | 355 | yes |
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

### Runs with a client and a model (2026-12-16)

Two clients replayed the three tasks and the short variant against `examples/mcp-code/`, five times each: **Claude Code
2.1.348** with `claude-sonnet-5-5`, and **Codex CLI 0.177.4** with `gpt-6.1-terra` (medium reasoning effort), both
non-interactive, on Linux with WebKitGTK under Xvfb. All 100 runs gave the expected answer. The records, the prompts and
the client configurations are in [`code-mode/runs/`](code-mode/runs/); figures are the median and, in parentheses, the range.

- **Claude Code is the client without code mode**: in print mode it offered no tool that runs code, so it has no
  `client-code` row.
- **Codex is the client with one**, and every model of its catalogue runs in it by default (`tool_mode: code_mode_only`).
  Its `direct` and `webfront-code` rows therefore use an override of the catalogue (`tool_mode: direct`): they measure what
  the executor changes for such a model, not a configuration Codex ships.
- Input tokens include what was served from the provider's cache. The two clients have different system prompts and count
  differently: compare the modes of one client, not one client with the other.
- Other builds were running on the machine, so durations include that load.

| Task | Client | Mode | Success | Input tokens (of which cached, median) | Output tokens | Model turns | Characters read | Duration s |
| --- | --- | --- | ---: | --- | --- | --- | --- | --- |
| loop | Claude Code | direct | 5/5 | 16,187 (16,181 to 16,190) (14,977) | 647 (641 to 650) | 3 (3 to 3) | 550 (550 to 550) | 5.5 (5.3 to 5.6) |
| loop | Claude Code | webfront-code | 5/5 | 17,695 (17,689 to 17,698) (17,137) | 218 (212 to 221) | 3 (3 to 3) | 848 (848 to 848) | 3.7 (3.4 to 3.9) |
| loop | Codex | direct | 5/5 | 177,757 (177,757 to 177,887) (174,863) | 280 (280 to 290) | 14 (14 to 14) | 958 (958 to 958) | 22.6 (20.4 to 24.6) |
| loop | Codex | client-code | 5/5 | 50,246 (50,210 to 50,274) (49,007) | 159 (143 to 172) | 4 (4 to 4) | 2,407 (2,407 to 2,407) | 10.1 (9.2 to 11.0) |
| loop | Codex | webfront-code | 5/5 | 46,624 (46,612 to 46,654) (44,982) | 154 (150 to 164) | 4 (4 to 4) | 2,171 (2,171 to 2,171) | 9.8 (9.6 to 14.1) |
| search | Claude Code | direct | 5/5 | 1,025,230 (857,421 to 1,437,656) (736,702) | 2,689 (2,606 to 2,868) | 8 (7 to 10) | 437,527 (437,527 to 483,935) | 26.1 (25.5 to 30.0) |
| search | Claude Code | webfront-code | 5/5 | 12,078 (11,604 to 19,107) (11,248) | 340 (293 to 452) | 2 (2 to 3) | 842 (178 to 2,241) | 4.2 (3.8 to 4.5) |
| search | Codex | direct | 5/5 | 3,182,622 (3,182,292 to 3,373,589) (2,992,102) | 811 (800 to 814) | 31 (31 to 31) | 438,513 (438,513 to 438,513) | 61.0 (53.4 to 71.0) |
| search | Codex | client-code | 5/5 | 37,325 (37,320 to 37,346) (36,344) | 231 (225 to 257) | 3 (3 to 3) | 1,680 (1,680 to 1,680) | 10.3 (9.8 to 13.6) |
| search | Codex | webfront-code | 5/5 | 46,810 (46,782 to 46,815) (45,072) | 214 (198 to 218) | 4 (4 to 4) | 2,297 (2,297 to 2,297) | 11.0 (9.9 to 11.3) |
| build | Claude Code | direct | 5/5 | 44,105 (39,086 to 44,536) (41,966) | 621 (592 to 641) | 8 (7 to 8) | 312 (312 to 343) | 8.7 (8.0 to 9.2) |
| build | Claude Code | webfront-code | 5/5 | 11,876 (11,867 to 11,966) (11,364) | 222 (213 to 237) | 2 (2 to 2) | 466 (466 to 491) | 3.5 (3.4 to 3.6) |
| build | Codex | direct | 5/5 | 171,249 (158,548 to 171,249) (168,909) | 253 (253 to 255) | 14 (14 to 14) | 720 (720 to 720) | 21.8 (20.6 to 22.6) |
| build | Codex | client-code | 5/5 | 37,472 (37,419 to 37,788) (36,549) | 219 (203 to 250) | 3 (3 to 3) | 1,714 (1,545 to 2,392) | 10.1 (9.5 to 11.6) |
| build | Codex | webfront-code | 5/5 | 46,932 (46,920 to 46,953) (45,184) | 182 (178 to 189) | 4 (4 to 4) | 2,162 (2,162 to 2,162) | 10.9 (10.1 to 13.6) |
| short | Claude Code | direct | 5/5 | 14,932 (14,932 to 14,932) (14,926) | 117 (117 to 117) | 3 (3 to 3) | 67 (67 to 67) | 2.9 (2.8 to 3.1) |
| short | Claude Code | webfront-code | 5/5 | 11,336 (11,336 to 16,978) (11,332) | 120 (117 to 120) | 2 (2 to 3) | 122 (67 to 122) | 2.8 (2.6 to 2.9) |
| short | Codex | direct | 5/5 | 56,988 (45,114 to 60,021) (53,032) | 114 (85 to 116) | 5 (4 to 5) | 135 (135 to 135) | 10.3 (7.9 to 14.1) |
| short | Codex | client-code | 5/5 | 37,157 (37,157 to 37,157) (36,141) | 102 (102 to 102) | 3 (3 to 3) | 1,841 (1,841 to 1,841) | 7.6 (7.4 to 11.5) |
| short | Codex | webfront-code | 5/5 | 46,585 (46,562 to 46,640) (44,964) | 135 (123 to 149) | 4 (4 to 4) | 2,188 (2,188 to 2,188) | 10.2 (8.5 to 10.4) |

Reading the table:

- **Large results and loops are where a script pays.** For the log search, direct calls take about 1.0 million input tokens
  with Claude Code and 3.2 million with Codex; one script takes 12,000 and 37,000 to 47,000. The sequential build goes from
  44,000 to 12,000 tokens with Claude Code and from 171,000 to 37,000 to 47,000 with Codex.
- **A client with its own code mode gains nothing from WebFront's.** Codex with its code mode reads fewer tokens than with
  `code_read` and `code_run` on the search, the build and the short task (37,000 against 47,000), because the model first
  reads the declarations (`code_api`) and spends one more turn. The loop is the exception (50,000 against 47,000). The
  direct catalogue with output schemas is what such a client needs.
- **A loss on a small loop.** With Claude Code, the eleven measures cost more input tokens in a script than in direct calls
  (17,700 against 16,200), since the model calls them in parallel within one turn; the script writes a third of the output
  and ends sooner (3.7 s against 5.5 s).
- **The short task did not cost more**, contrary to what the protocol expected: with Claude Code one script replaces two
  turns (11,300 against 14,900 tokens, four runs of five). It writes no less, and with Codex it writes more (135 against
  114 output tokens).

### What the client's script received (2026-12-16)

Codex CLI 0.177.4, one probe against a server whose text and structured values differ, to tell them apart:

| Tool | The script receives |
| --- | --- |
| with an `outputSchema` | an object: the whole tool result, `content` and `structuredContent` |
| without one | the same object, `content` and `structuredContent` |
| answering `isError` | the same kind of object with `isError: true`; no exception is thrown |

A script written for Codex therefore reads `structuredContent` itself and tests `isError`. WebFront's own scripts differ:
`tools.<name>()` returns the value and throws a `ToolError` on a failure. Claude Code had no code mode to observe.
