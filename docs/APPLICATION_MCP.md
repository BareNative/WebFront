# The application's MCP

An application can serve its own functions to MCP clients: a coding agent in a terminal, or an assistant that shows MCP
Apps views. This is a part of the product, decided in [ADR-030](adr/ADR-030-mcp-de-l-application-et-mcp-apps.md).

## Two MCPs, two authorities

| | The application's MCP | The developer automation |
| --- | --- | --- |
| Header | `<webfront/mcp/Application.hpp>` | `<webfront/automation/...>` ([AUTOMATION](AUTOMATION.md)) |
| Serves | The functions the application exposes | The developer environment: `wf`, its state |
| In a distribution build | Yes | No, it does not compile |
| Authority | The application's own | A development session and its grants |

They share the listener's code and nothing else: each has its own port, token, MCP sessions, catalogue and private
directory. No tool of one appears in the other.

## Declaring tools

```cpp
#include <webfront/mcp/Application.hpp>

app.cppFunction("measure", measure, webfront::callers::localView,
                webfront::mcp::expose{.model = true, .app = true, .readOnly = true, .description = "Measure a signal on a pin"});

app.mcpTool("who", [](const webfront::mcp::Call& call) { return call.client; },
            webfront::mcp::expose{.model = true, .description = "Name the calling client"});

auto mcp = webfront::mcp::serve(app, {.name = "bench", .version = "1.0.0", .instructions = text});
```

- `cppFunction` with an `expose` registers the function once, for the page and as a tool. It takes only business
  arguments: nothing, or one structure described with `webfront::bridge::Struct<T>`. The calling `UI` and `mcp::Call` do not
  compile there; when the two sides differ, register an adapter for each, calling the same operation.
- `app.mcpTool` declares a tool of MCP alone. It may take `const webfront::mcp::Call&` first: the tool's name, the
  session's number, the name the client declares and the audiences of the tool.
- `webfront::bridgeFunctions(app)` takes an `expose` too, for the units that include only `Bridge.hpp`.
- Argument and result types are those of [BRIDGE_TYPES](BRIDGE_TYPES.md#what-crosses-the-applications-mcp).
- A name is 1 to 128 letters, digits, `_`, `-` or `.`, unique, outside the reserved `webfront.` prefix. A description and
  at least one audience are required. `serve` closes the catalogue: a later declaration throws.
- A function registered for the page alone is never a tool. Without a call to `serve`, nothing listens.

## Tools with their own schemas

The values of a tool are those of the [value contract](BRIDGE_TYPES.md#what-crosses-the-applications-mcp): described
structures, no map, no value of several types, no free object. A tool that needs them gives its schemas, as a fourth
argument of `mcpTool`:

```cpp
app.mcpTool(
    "circuit_edit",
    [](const webfront::mcp::Call& call, std::string_view arguments) {
        return webfront::mcp::JsonResult{.structured = R"({"revision":3})", .text = {}};
    },
    webfront::mcp::expose{.model = true, .description = "Edit the circuit"},
    webfront::mcp::JsonSchema{.input = R"({"type":"object","properties":{"operations":{"type":"array"}}})"});
```

- The function takes the arguments as JSON text (`std::string` or `std::string_view`), after an optional
  `const mcp::Call&`, and returns a `mcp::JsonResult`, or a `webfront::ResultTask` of it.
- **The schema is announced, not enforced.** WebFront checks that the arguments are a JSON object whose members are named
  once, within the limits of every message (60,000 bytes, 32 levels); the function checks the rest, with its own JSON
  library, and treats every value as untrusted.
- `structured` is the `structuredContent`, a JSON object or empty; `text` is the text for the model, `structured` when
  empty. A result that is not so, or longer than `Options::resultLimit` (1 MiB by default, for each of the two), is an
  error of the call. With an output schema every result has structured content; WebFront does not check it against the
  schema.
- A schema is a JSON object of `"type":"object"`. Such a tool is of the model alone: `.app` is refused, since a view
  converts values from the C++ descriptions.

## Results for a program as well as for a model

A client that writes code against your tools (the code mode of Claude Code or Codex, or the executor of
[ADR-032](adr/ADR-032-execution-de-code-par-l-agent.md)) can use a result only if it knows its shape, and reads
`structuredContent` or the text, depending on the client. Describe a result for both readers:

- **Announce the output schema.** A tool declared with described structures always does. A tool with its own schemas
  announces one only if you give `JsonSchema::output`: in a development build, `serve` logs one warning for each tool of the
  model that gives none. Nothing changes in the catalogue until you add the schema, and the warning is absent from a
  distribution build.
- **Return compact JSON text.** Leave `JsonResult::text` empty, so that the text is `structured`, or write it compact: the
  indented text of a measured result takes 2,731 characters, against 1,843 for its structured value. Every character of the
  text enters the model's context; a program ignores it.
- **Give every field a stable name and type.** A program branches on a field and loops on an array: a result whose members
  appear and disappear, or that mixes a number and a message in one field, leaves it to guess. Say in the schema, with
  `description`, what a field means and its unit.
- **Keep a failure in the error, not in the result.** A refusal is an error with a code and a message (`isError`), which a
  program catches; a result that carries `"ok": false` is read as a success.

### TypeScript declarations of the catalogue

`mcp::typeScriptDeclarations(app, "name")`, or `service->declarations()` once the service runs, writes the TypeScript
declarations of the tools of the model, from the same schemas the tools announce:

```ts
declare const tools: {
  /** Measure a signal on a pin. Read-only. */
  measure(input: { pin: number; label: string }): Promise<{ value: number; unit: string }>;
};
```

- A tool is a method of `tools` that takes its arguments as one object and resolves to its structured result. A result
  that is not a structure is the object `{ value }` the output schema announces; a tool without result resolves to `void`;
  a tool with its own schemas and no output schema resolves to `unknown`.
- A schema this translator does not read (`$ref`, an unknown `type`) becomes `unknown`, never an error: the declaration is
  wider than the schema, not wrong. It reads `type`, `properties`, `required`, `items`, `prefixItems`, `enum`, `const`,
  `anyOf`, `oneOf`, `allOf`, `additionalProperties` and `description`.
- `DeclarationOptions{.readOnlyOnly = true}` keeps the tools that never write. A tool for a view alone is never declared.
- Put the text in a project that runs `wf check`: it is accepted there like any `.d.ts`, and `wf check` then verifies a
  script against it. The developer journey of the repository does so (`JourneyMcpDeclarations`).

## Who is admitted

The page keeps the whole access requirement of its function (`callers::Requirement`, composed predicates included). MCP
never evaluates it: its admission is the token of the service and the catalogue of the session. In the example above an
ordinary browser is refused `measure`, the proven view of an embedded window runs it, and so does an MCP client that holds
the token.

A client that declares the MCP Apps extension (`io.modelcontextprotocol/ui`) is offered every tool, with
`_meta.ui.visibility`; any other client sees the `.model` tools only, and another name is an unknown tool. The audiences
are declarations: even a conforming host may call a tool for a view without a person asking.

## Calls

Every call runs on the application's server context, like the page's calls: keep a synchronous tool quick, return a
`webfront::ResultTask<R>` to wait for something ([ASYNC_EXECUTION](ASYNC_EXECUTION.md#calls-of-the-applications-mcp)), and
expect no answer before the server runs. A call not answered within `Options::callTimeout` (30 seconds) gets `webfront.timeout`; one that
had not started does not start. At most 64 calls are queued or suspended at once (a call counts until its task is destroyed, and a task that ignores its stop request holds its place until the application stops); the next ones fail at once with
`webfront.error`. A call and the observer belong to the application, not to the service: closing the service does not wait
for them, so what they capture lives as long as the application. A call ended this way stops its task: a stop callback of the task runs on the thread that ends the call, which is
the one that answers the client, so keep it short. A function shared with the page that answers later returns an owning
type (`std::string`, not `std::string_view`). A result has `structuredContent` described by the tool's `outputSchema` and a text; a
failure is `isError` with `_meta["webfront/error"]` holding `code` and `message`: `webfront.malformed` for an argument
outside the contract, the code of a `webfront::BridgeError`, or `webfront.error` (which is also what a result that cannot be
sent gets: the tool ran). `serve` is called, like the registration of the tools, before the application serves and from the thread
that destroys it.

`Options::onCall` is told, on the server context (on the thread that ends the call when a stopped call finishes inline), the tool, session, client, audiences, duration and outcome of each call.
Arguments are left out unless `Options::reportArguments` is set. Refused HTTP requests never reach it.

## Sessions

`Options::onSession` is told, on the server context, of each session whose `initialize` succeeded: its number, the name
and version the client declares, and the headers named in `Options::sessionHeaders` that the `initialize` request carried
once. An application that starts a client itself can write such a header in the client's configuration, to know which of
its clients has joined. These are declarations of the client, cut to 64 bytes, and prove nothing: the token alone admits.
`Authorization`, `Cookie`, `Proxy-Authorization` and `Mcp-Session-Id` are refused. A session that opens while 64 calls
wait for the application is not reported.

## Writes

`mcp->setWritesAllowed(false)` lets a person keep the hand: every tool that writes is refused (`webfront.denied`) just
before it would start, calls already queued included. A write already started goes on.

- A tool writes unless its declaration says otherwise. `.readOnly = true` declares a tool that never changes anything,
  announced with `readOnlyHint`.
- `.writesConditionally = true` declares a tool that stays callable and changes something only when allowed, such as a
  bench whose verdict is always readable and whose upload is optional. It is announced with `readOnlyHint: false`. Read
  `call.writesAllowed()` just before the change and say in the result what was not done.
- For the switch not to move between that reading and the change, call `setWritesAllowed` on the application's context
  too: from a page callback or a task of `app.spawn`.

`Options::writesAllowed` sets the position the service opens with.

## The token

`serve` draws a new 256-bit token and writes the client configuration, `mcp.json`, in a private directory of this service
(`mcp->configuration()`, mode 0600). Give it to a client that was started apart from the application.

`Options::token` replaces the drawn token by one of the application, 32 to 1024 visible ASCII characters without spaces,
so that a client configured by a file, with a port also chosen, stays configured across restarts. It must be a secret as
hard to guess as a drawn one, which the application keeps out of the project and of its arguments: it is not revoked by
closing the service, and whoever learnt it once keeps it. Authentication cannot be turned off.

For a client the application starts itself, such as an agent in a `PtyPage` terminal, `mcp->clientEnvironment()` gives
`WEBFRONT_MCP_URL`, `WEBFRONT_MCP_TOKEN` and `WEBFRONT_MCP_CONFIG` to add to the environment of the program.

- **Every command that client runs inherits the token**, and so can call every tool. Give it only to a client you would
  let use them.
- The token is never logged and never part of a URL or a page.
- Destroying the service, or the application's shutdown, closes the listener, revokes the token and removes the
  directory. A restart draws another token, so an old configuration is refused.

## Connecting a host without a relay

The token changes at each launch: leave it out of the host's configuration and out of the URL, and give it to the host
through its environment or its secret store. With `jq`, from the `mcp.json` whose path the application prints:

```sh
config=/path/to/mcp.json  # the path the application prints (mcp->configuration())
export WEBFRONT_MCP_URL="$(jq -r '.mcpServers[].url' "$config")"
export WEBFRONT_MCP_TOKEN="$(jq -r '.mcpServers[].headers.Authorization | ltrimstr("Bearer ")' "$config")"
```

Start the host from that shell: it, and what it runs, inherit the token. Quit it first: a desktop application that keeps a
single instance does not take the variables of a second launch, the one already running keeps its own. The port also
changes at each launch unless the application gives one (`Options::port`); give one for a host whose configuration holds a
literal URL.

Goose (`~/.config/goose/config.yaml`; both variables are substituted, so this entry stays valid, and Goose desktop 1.63.0
kept the references, not their values, when it rewrote the file). Without the variables, it reports that the extension
failed to load:

```yaml
extensions:
  measure:
    type: streamable_http
    name: measure
    enabled: true
    uri: ${WEBFRONT_MCP_URL}
    env_keys: [WEBFRONT_MCP_URL, WEBFRONT_MCP_TOKEN]
    headers:
      Authorization: Bearer ${WEBFRONT_MCP_TOKEN}
```

Vibe CLI (`~/.vibe/config.toml`; Vibe Desktop has not been tried with this entry), and Codex and ChatGPT Desktop
(`~/.codex/config.toml`):

```toml
# Vibe
[[mcp_servers]]
name = "measure"
transport = "streamable-http"
url = "http://127.0.0.1:9100/mcp"
api_key_env = "WEBFRONT_MCP_TOKEN"

# Codex
[mcp_servers.measure]
url = "http://127.0.0.1:9100/mcp"
bearer_token_env_var = "WEBFRONT_MCP_TOKEN"
```

VS Code (`.vscode/mcp.json`; VS Code asks for the token and keeps it in its secret storage, under the `id` of the input:
a new launch draws a new token, so clear the stored value or change the `id`):

```json
{
  "inputs": [{ "type": "promptString", "id": "webfront-token", "description": "WebFront MCP token", "password": true }],
  "servers": {
    "measure": {
      "type": "http",
      "url": "http://127.0.0.1:9100/mcp",
      "headers": { "Authorization": "Bearer ${input:webfront-token}" }
    }
  }
}
```

In the one try of VS Code 1.150.0, the Copilot session of the chat was not given the tools of a server so declared, and its
agent looked for the token on the machine with shell commands: check that the tool is listed in the chat, and refuse those
commands. A `401` or `403` makes VS Code offer an OAuth login, which WebFront does not have: cancel it.

The Codex and Vibe entries match the connection checks of [PROJECT_STATUS](PROJECT_STATUS.md). The Goose entry was tried
with Goose desktop 1.63.0 and the VS Code one with VS Code 1.150.0, both on Linux and without a relay.

## Views (MCP Apps)

A view is a page of the application that a host shows in its conversation. Build it as one document and name it in the
tools it shows:

```cmake
webfront_mcp_view(MyApp NAME measure ENTRY ui/views/measure.html)
```

```cpp
webfront::mcp::expose{.model = true, .app = true, .view = "measure", .description = "Measure a signal on a pin"}
```

- The build puts in the document the scripts, style sheets, images and fonts that the page names by a relative path.
  Module scripts that import must be bundled first. A tag in lower case with a quoted value that names something external fails the build. Only
  such tags are read (a tag in upper case, `<IMG SRC="https://...">`, is left as written, and so is one whose attribute follows a `/` or whose earlier value holds a `>`). A script with `defer` or `async` and a style sheet with `media`, `disabled` or `title` are refused, since inlining would change what they do: a `url()` in a `style` attribute, a reference of an SVG or an `a` is left as written, and a tag in a
  comment is read like any other.
- The view registers itself before `main`, and `serve` serves it as `ui://<name>/measure` (`text/html;profile=mcp-app`)
  through `resources/list` and `resources/read`. `Options::views` adds views a program makes itself. A tool naming a view
  the application does not have is refused by `serve`.
- The view's content security policy and permissions are empty. `CONNECT_DOMAINS` and `RESOURCE_DOMAINS` declare public
  `https://` or `wss://` origins; this machine, a private, link-local or shared address and an address that is not
  four decimal numbers are refused.
- A `resources/read` answer takes at most 2 MiB: `MAX_BYTES` at build and `Options::resourceLimit` at `serve` are two
  limits, so raise both for a larger view. The build counts the document as JSON with 1 KiB for the envelope; `serve`
  adds the table of the tools of the view, so keep some margin.
- A client that did not declare MCP Apps is offered no view, no `_meta.ui` and no tool of the views alone.

### The page of a view

Write it like a page of the window, with `<script src="/WebFront.js"></script>`: in the view, the build puts its own
bridge there (`js/mcp/WebFrontView.js`). A page that does not load `/WebFront.js` gets no bridge, and may use its own MCP
Apps client; `/WebFront.js?v=1` and other spellings are refused. `await webFront.ready`, then `webFront.cppFunction(name)(...)` calls the tool of
that name, with the values the window uses: a structure is the tuple of its fields, a vector of numbers a typed array, an
empty optional `null`, `void` `undefined`. A failure of the tool carries its code (`webfront.malformed`, the code of a
`BridgeError`...); a refusal of the host itself (an unknown tool, an invalid request) is `webfront.error`. A view reaches
the tools declared `.app`; it has no `ui.jsFunction`, and the first read of `cppStream(name)(...)` rejects with
`webfront.unsupported`.

A call is abandoned after `webFront.defaultTimeout` milliseconds (30 000; set `webFrontViewTimeout` before the bridge
script to change it for the connection too), with `webfront.timeout`; a late answer is dropped. Abandoning a call, or
closing the view, does not undo what the server already started.

`webFront.host` exists in a view only:

- `capabilities`, `context` (theme, display mode, locale, dimensions...) and `info`;
- `on("context" | "inputpartial" | "input" | "result" | "cancel" | "teardown", handler)`; `value(name, result)` converts
  a reported result like the call would;
- `openLink(url)`, `sendMessage(text)`, `updateModelContext(...)`, `requestDisplayMode(mode)`, which reject with
  `webfront.unsupported` when the host did not offer them.

A call a view makes by itself, when it loads or on a timer, is not an action of the person: do not present it as one, and
keep `sendMessage` for what the person did.

## The frozen API of the views

[ADR-030](adr/ADR-030-mcp-de-l-application-et-mcp-apps.md), accepted, freezes this API of the views: it changes only through
an amendment of that decision.

- CMake: `webfront_mcp_view(<target> NAME <view> ENTRY <page> [CONNECT_DOMAINS …] [RESOURCE_DOMAINS …] [MAX_BYTES <n>])`.
- C++: `mcp::expose` with `.app` and `.view`; `mcp::View` (`name`, `html`, `connectDomains`, `resourceDomains`) and
  `mcp::Options::views`.
- The page: `webFront.ready` and `webFront.cppFunction` as in the window (a view has no stream), the global
  `webFrontViewTimeout`, and `webFront.host` with `capabilities`, `context`, `info`, `on` (`context`, `input`,
  `inputpartial`, `result`, `cancel`, `teardown`), `value`, `openLink`, `sendMessage`, `updateModelContext` and
  `requestDisplayMode`, declared in `js/mcp/WebFrontView.d.ts`.
- Limits: `MAX_BYTES` of `webfront_mcp_view` and `mcp::Options::resourceLimit`, 2 MiB by default.

## Example

`examples/mcp-measure/`, built on its own (`cmake -S examples/mcp-measure -B build-measure`, then
`cmake --build build-measure`), measures a pin of a simulated bench from its window, from an MCP
client and from the view of an MCP Apps host, one page serving the window and the view. It prints the path of its client
configuration: give that to your client (it holds the token). The `McpMeasureRecipe` test runs the exchange as a terminal
client and as a client with MCP Apps. The hosts it has been tried with are listed in [PROJECT_STATUS](PROJECT_STATUS.md).

The `McpReferenceHost` browser test runs the same measure on the reference host of the MCP Apps SDK (`basic-host`,
`ext-apps` 2.1.0). The test program serves the host's pages and a relay that adds the token to its calls, since a web page
cannot connect to the loopback listener; the relay is part of the test, not of WebFront. The host is built by `wf` from
sources and packages pinned by their SHA-512, with two changes: its client declares the MCP Apps extension, which the
reference host does not do and without which WebFront announces no view, and its sandbox is the other loopback name of
the test's listener.

A host may declare the MCP Apps extension and read a view without showing it. ChatGPT Desktop 26.1201.41126 does so
unless its staged rollout of views is on for the account, which nothing the server sends changes; the textual result of the
call is then all the person sees, so keep it useful ([PROJECT_STATUS](PROJECT_STATUS.md)).

The token and the loopback listener keep a browser page out: a host that is itself a web page cannot connect
([ADR-030](adr/ADR-030-mcp-de-l-application-et-mcp-apps.md), section 9).

## What a result can do to a model

A tool's result is read by a model that also reads the instructions of its user. A string that comes from a file, a device
or another user may contain text written to be followed as instructions. Return data, name its origin, bound its size, and
do not put in `instructions` or descriptions anything your application did not write. A decision that needs a person is
asked by the application on a channel it controls, not inferred from a call.

## Where an agent's script runs

An agent's script (ADR-032) runs in a Worker of a sandboxed frame of a web view of the application, and nowhere else: there
is no other JavaScript engine, not even as a fallback. `mcp::code::ScriptRunner` (`webfront/mcp/CodeRunner.hpp`) picks that
view and starts the script in it, or refuses it at once.

- The view is the application's own: it must carry the proof of the launch (`UI::isEmbeddedView()`). A page opened in the
  system browser claims whatever it likes, so it never runs a script.
- A visible window is chosen first. A view the application opened hidden (`Options::hidden` tells which) comes second.
- With no view, the runner asks the application to open a hidden one (`Options::openHidden`, called at most once at a time
  and never blocking) and waits for its proof for `openDelay` (10 s by default). Without that function, or if the view does
  not appear, the script is refused with `webfront.code.noview` and a message that says nothing was executed and that the
  tools can be called directly. The model reads it; it is not an error of the script.
- A view that goes away (the page reloads, the window closes) ends the scripts it ran with `webfront.code.viewlost`.

Which frontends can open a hidden view: WKWebView and WebView2 keep their window hidden (`ViewOptions::visible = false`, given
to a `BasicWF` by [`WKWebViewFrontendWithOptions`](WKWEBVIEW.md#window-visibility) or
[`WebView2FrontendWithOptions`](WEBVIEW2.md)), and
the application's own loop opens it. WebKitGTK and CEF have no hidden mode: with them, a script runs only while a window of
the application is visible, and a headless application refuses. A window that WebFront cannot hide is never faked.

A script in a visible window runs in a frame of one transparent pixel. In a hidden window, the engine may give the script what the
machine has left (WebView2 lowers the priority of the processes that show nothing): on a busy machine, leave it a longer
`Limits::duration`, or keep a window visible.

**Nothing bounds the memory of a script.** `Limits::duration` ends the call, not what the engine does with what the script
allocated: with WKWebView, WebKitGTK and WebView2, a script that allocates without end got the web process killed, and the
application's window with it, or left its page unresponsive ([observed by engine](PROJECT_STATUS.md#scripts-of-an-agent-isolation-by-engine)). Since a
script is written by a model, hence by whatever the model read, offer the tools only where losing the window is acceptable.
An
application can have the window load its page again, the running script then ending with `webfront.code.viewlost` and the
next one running in the new page ([lost web process](FRONTENDS.md#lost-web-process)).

## The tools that run scripts

An application activates them explicitly with `mcp::code::CodeTools` (`webfront/mcp/CodeTools.hpp`); one that does not has no
tool that runs code, and a client never sees one.

```cpp
auto code    = webfront::mcp::code::CodeTools<App>::enable(app, {.clients = [](std::string_view client) { return client == "my-agent"; }});
auto service = webfront::mcp::serve(app, {.name = "bench", .offerTool = code->offer()});   // before serve: enable; after: attach
code->attach(*service);
```

- `code_read` runs a script that may call the tools that only read; `code_run` one that may call every tool of the model, the
  write switch deciding for each call as for a direct call (`enable` with `allowRun = false` leaves `code_run` out).
- `code_api` gives the TypeScript declarations of the `tools` object of each (`mcp::typeScriptDeclarations`), without the three
  tools, which a script cannot call: a script that tries gets `webfront.notFound`.
- A script is the body of an async function. It returns a JSON value, and the answer is `{value, log, logCut, calls}`. A script
  that throws, runs too long, makes too many calls or loses its view is a tool error with the code `webfront.code.script`,
  `webfront.timeout`, `webfront.code.limit` or `webfront.code.viewlost`, and the message carries the log. The value nests at
  most 31 levels, since the answer wraps it and an MCP message nests at most 32; a deeper one is `webfront.malformed`.
- `Options::clients` says which clients are offered the three tools and may call them, by the name they gave `initialize`
  (`mcp::Options::offerTool` is the general hook). A client that is not admitted has no such tool in its catalogue.
- A script makes at most 256 calls, and at most 8 of them at once (`Limits::calls`, `Limits::concurrent`): a ninth call in progress ends it with `webfront.code.limit`, so a loop over many calls runs them in groups of eight with `Promise.all`.
- The call that ends first ends the script: a client that cancels, a session that closes, the delay of `Limits::duration`
  (20 s) or the application that stops. Each call a script makes is reported with its execution number
  (`CallReport::execution`, `nested`), and with the `onCall` observer.
- Keep the `code` handle alive as long as the service: the tools hold it weakly, and fail ("The tools that run scripts are
  gone") once it is destroyed. A helper that returns only the service has to hand the handle back with it.

## When to enable the tools that run scripts

Measured on the fixture of [CODE_MODE_BASELINE](CODE_MODE_BASELINE.md#results) (2026-12-16, no model: the calls and the
characters a model would exchange). Enable them when an agent's work is a loop of independent calls, a search through a
result too large to read, or a long sequence of dependent calls, and the interesting part is the final answer:

| Task | Turns, direct | Turns, script | Characters read, direct | Characters read, script |
| --- | ---: | ---: | ---: | ---: |
| 11 measures | 12 | 1 | 2,592 | 293 |
| a log of 20,000 lines | 29 | 1 | 907,389 | 457 |
| 8 dependent stages | 12 | 1 | 2,016 | 235 |
| 2 calls | 2 | 1 | 372 | 365 |

With a model, the gain is large where the results are large. Median input tokens over five runs on the same fixture
([records](CODE_MODE_BASELINE.md#results), 2026-12-16): Claude Code 2.1.348 with `claude-sonnet-5-5`, which has no code mode
of its own, and Codex CLI 0.177.4 with `gpt-6.1-terra`, which has one:

| Task | Claude Code, direct | Claude Code, script | Codex, direct | Codex, its own code mode | Codex, script |
| --- | ---: | ---: | ---: | ---: | ---: |
| 11 measures | 16,187 | 17,695 | 177,757 | 50,246 | 46,624 |
| a log of 20,000 lines | 1,025,230 | 12,078 | 3,182,622 | 37,325 | 46,810 |
| 8 dependent stages | 44,105 | 11,876 | 171,249 | 37,472 | 46,932 |
| 2 calls | 14,932 | 11,336 | 56,988 | 37,157 | 46,585 |

So offer the tools (`Options::clients`) to a client without a code mode of its own, and leave the direct catalogue, with
output schemas, to one that has it.

Prefer the direct call:

- for a few calls with small results: a script saves no characters and the model first reads the declarations of the tools
  (`code_api`, about 4.8 thousand characters for five tools); with Claude Code the eleven measures, which it calls in
  parallel, cost a little more in a script;
- when each result must be read and judged by the model, or by a person, before the next step: a script runs on without
  looking;
- when the application has no window, or runs only in a browser tab: a script runs only in a window of the application, and
  is otherwise refused with `webfront.code.noview`;
- when the client already has its own code mode: its sandbox is the one it was built with, and the measures above show no
  gain from a second one. The two can coexist: the application's tools stay available directly.

What a script cannot do is the point, not a limit to work around: no network, no files, no page, only the tools the
application exposes to the model, each one through the audience, the write switch and the report of a direct call. A tool
that must never run inside a script is not exposed to the model, or is guarded on its `Call` (`call.execution != 0` tells a
call made by a script).

The `examples/mcp-code/` example (standalone, `cmake -S examples/mcp-code -B build-code`) serves the five tools of the
fixture with the three code tools, and shows in its window each call a script makes as it happens.
