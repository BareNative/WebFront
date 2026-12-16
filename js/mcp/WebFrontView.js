// The bridge of a WebFront page shown as an MCP Apps view (ADR-030 section 6): `webFront.ready`, `webFront.cppFunction`
// and `webFront.host`, over JSON-RPC with the host that frames the view. webfront_mcp_view() puts this script in a view
// where the page loads /WebFront.js, so the same page runs in the window and in the view.
//
// A call goes to the application's MCP tool of the same name. The values keep the shapes they have in the window, from the
// table that webfront::mcp::serve writes in the document (<script id="webfront-tools">).
(global => {
    "use strict";

    const protocolVersion = "2026-01-26";
    const longestDelay = 0x7fffffff;
    const parent = global.parent;
    const tableElement = global.document.getElementById("webfront-tools");
    const tools = new Map(Object.entries(tableElement ? JSON.parse(tableElement.textContent) : {}));

    /// An Error with a read-only `code`, as the window's bridge rejects with.
    function bridgeError(code, message) {
        const error = new Error(message);
        Object.defineProperty(error, "code", {value: code, enumerable: true, writable: false, configurable: false});
        return error;
    }

    class WebFrontList {
        constructor(items) {
            this.items = Array.from(items);
        }
    }

    // By tag, not instanceof: a value may come from another frame of the page.
    const tag = value => Object.prototype.toString.call(value).slice(8, -1);

    /// The elements of what the window accepts for a C++ container, null otherwise.
    function elementsOf(value) {
        if (Array.isArray(value))
            return value;
        if (value && Array.isArray(value.items))
            return value.items;
        return tag(value) === "Set" || tag(value) === "Map" ? Array.from(value) : null;
    }

    /// The JSON of a value as the window would send it, following its type in the table.
    function encode(value, type, place) {
        const refuse = expected => {
            throw bridgeError("webfront.malformed", `${place}: expected ${expected}`);
        };
        if (type === "b")
            return typeof value === "boolean" ? value : refuse("a boolean");
        if (type === "s")
            return typeof value === "string" ? value : refuse("a string");
        if (type === "n")
            return Number.isFinite(value) ? value : refuse("a finite number");
        if ("o" in type)
            return value === null || value === undefined ? null : encode(value, type.o, place);
        if ("a" in type) {
            const elements = tag(value) === type.a ? Array.from(value) : elementsOf(value);
            return elements ? elements.map((element, index) => encode(element, "n", `${place}[${index}]`)) : refuse(`a ${type.a}`);
        }
        if ("l" in type) {
            const elements = elementsOf(value);
            return elements ? elements.map((element, index) => encode(element, type.l, `${place}[${index}]`)) : refuse("a list");
        }
        if ("m" in type) {
            const entries = elementsOf(value) ?? refuse("a dictionary");
            const object = {};
            for (const entry of entries) {
                if (!Array.isArray(entry) || entry.length !== 2 || typeof entry[0] !== "string")
                    return refuse("a dictionary of [text, value] entries");
                if (Object.hasOwn(object, entry[0]))
                    return refuse(`a dictionary with the key ${JSON.stringify(entry[0])} once`);
                Object.defineProperty(object, entry[0], {value: encode(entry[1], type.m, `${place}[${JSON.stringify(entry[0])}]`), enumerable: true, writable: true, configurable: true});
            }
            return object;
        }
        if ("v" in type) {
            if (!Array.isArray(value) || value.length !== 2 || !Number.isInteger(value[0]) || value[0] < 0 || value[0] >= type.v.length)
                return refuse(`[index, value] with an index below ${type.v.length}`);
            return {index: value[0], value: encode(value[1], type.v[value[0]], `${place}[1]`)};
        }
        if (!Array.isArray(value) || value.length !== type.t.length)
            return refuse(`a tuple of ${type.t.length} fields`);
        return Object.fromEntries(type.t.map(([name, field], index) => [name, encode(value[index], field, `${place}.${name}`)]));
    }

    /// The value the window would receive for the JSON of a result.
    function decode(json, type) {
        const malformed = () => {
            throw bridgeError("webfront.malformed", "The result does not have the shape of the tool");
        };
        if (type === "b" || type === "s" || type === "n")
            return typeof json === {b: "boolean", s: "string", n: "number"}[type] ? json : malformed();
        if ("o" in type)
            return json === null ? null : decode(json, type.o);
        if ("a" in type)
            return Array.isArray(json) ? global[type.a].from(json) : malformed();
        if ("l" in type)
            return Array.isArray(json) ? json.map(element => decode(element, type.l)) : malformed();
        if ("m" in type)
            return json && typeof json === "object" && !Array.isArray(json) ? Object.keys(json).map(key => [key, decode(json[key], type.m)]) : malformed();
        if ("v" in type)
            return json && typeof json === "object" && Number.isInteger(json.index) && json.index >= 0 && json.index < type.v.length
                ? [json.index, decode(json.value, type.v[json.index])]
                : malformed();
        return json && typeof json === "object" ? type.t.map(([name, field]) => decode(json[name], field)) : malformed();
    }

    /// The value of a CallToolResult, or its failure thrown.
    function resultValue(name, result) {
        if (result?.isError) {
            const failure = result._meta?.["webfront/error"];
            const text = result.content?.find(block => block.type === "text")?.text;
            throw bridgeError(failure?.code ?? "webfront.error", failure?.message ?? text ?? `${name} failed`);
        }
        const tool = tools.get(name);
        if (!tool)
            throw bridgeError("webfront.notFound", `The view has no tool named ${name}`);
        if (tool.out === null)
            return undefined;
        const content = result?.structuredContent;
        if (!content)
            throw bridgeError("webfront.malformed", `${name} answered no structured content`);
        // A structure is the content itself; any other value is under `value`.
        return decode(typeof tool.out === "object" && "t" in tool.out ? content : content.value, tool.out);
    }

    class ViewHost {
        #bridge;
        #handlers = new Map();
        #last = new Map();
        capabilities = {};
        context = {};
        info = null;

        constructor(bridge) {
            this.#bridge = bridge;
        }

        /// `event` is "context" (the whole context after a change), "inputpartial", "input", "result", "cancel" or
        /// "teardown". The last input, result and cancellation are given again to a late subscriber. Returns the
        /// function that unsubscribes.
        on(event, handler) {
            let handlers = this.#handlers.get(event);
            if (!handlers)
                this.#handlers.set(event, handlers = new Set());
            handlers.add(handler);
            if (this.#last.has(event))
                handler(this.#last.get(event));
            return () => handlers.delete(handler);
        }

        emit(event, value) {
            if (event === "input" || event === "result" || event === "cancel")
                this.#last.set(event, value);
            for (const handler of this.#handlers.get(event) ?? []) {
                try {
                    handler(value);
                } catch (error) {
                    global.console.error(error);
                }
            }
        }

        /// The value of a result the host reports, as the call of `name` would have returned it.
        value(name, result) {
            return resultValue(name, result);
        }

        #command(supported, what, method, params) {
            if (!supported)
                return Promise.reject(bridgeError("webfront.unsupported", `The host does not ${what}`));
            return this.#bridge.request(method, params).then(result => {
                if (result?.isError)
                    throw bridgeError("webfront.denied", `The host refused to ${what}`);
                return result;
            });
        }

        openLink(url) {
            return this.#command(this.capabilities.openLinks, "open links", "ui/open-link", {url: String(url)}).then(() => {});
        }

        /// Adds a message of the person to the conversation: call it for an action of theirs only.
        sendMessage(text) {
            return this.#command(this.capabilities.message, "accept messages", "ui/message",
                {role: "user", content: [{type: "text", text: String(text)}]}).then(() => {});
        }

        updateModelContext(context) {
            return this.#command(this.capabilities.updateModelContext, "accept model context", "ui/update-model-context",
                context).then(() => {});
        }

        requestDisplayMode(mode) {
            return this.#command(this.context.availableDisplayModes?.includes(mode), `offer the ${mode} display mode`,
                "ui/request-display-mode", {mode}).then(result => result.mode);
        }
    }

    class WebFrontView {
        #pending = new Map();
        #lastId = 0;
        #state = "opening";

        constructor() {
            /// Milliseconds a request to the host is awaited; a page sets `webFrontViewTimeout` before this script to
            /// change it, then `webFront.defaultTimeout`.
            this.defaultTimeout = global.webFrontViewTimeout ?? 30000;
            this.host = new ViewHost(this);
            global.addEventListener("message", event => this.#receive(event));
            this.ready = this.#open();
            this.ready.catch(() => {});  // a page that never awaits it
        }

        async #open() {
            if (parent === global)
                throw bridgeError("webfront.disconnected", "This view is not shown by a host");
            const result = await this.request("ui/initialize", {
                protocolVersion,
                appInfo: {name: global.document.title || "WebFront view", version: "1.0.0"},
                appCapabilities: {},
            });
            if (this.#state === "closed")
                throw bridgeError("webfront.disconnected", "The host closed the view");
            Object.assign(this.host, {capabilities: result.hostCapabilities ?? {}, info: result.hostInfo ?? null});
            this.host.context = result.hostContext ?? {};
            this.#state = "linked";
            this.#send({method: "ui/notifications/initialized", params: {}});
            this.#reportSize();
        }

        #reportSize() {
            if (!global.ResizeObserver)
                return;
            let last = "";
            new global.ResizeObserver(() => {
                const root = global.document.documentElement;
                const params = {width: Math.ceil(root.scrollWidth), height: Math.ceil(root.getBoundingClientRect().height)};
                if (this.#state === "linked" && last !== (last = `${params.width}x${params.height}`))
                    this.#send({method: "ui/notifications/size-changed", params});
            }).observe(global.document.documentElement);
        }

        // The host's origin is not known to a view: its messages are recognised by their source.
        #send(message) {
            parent.postMessage({jsonrpc: "2.0", ...message}, "*");
        }

        /// A JSON-RPC request to the host, abandoned after `timeout` milliseconds or when `signal` aborts.
        request(method, params, {signal, timeout = this.defaultTimeout} = {}) {
            return new Promise((resolve, reject) => {
                if (this.#state === "closed")
                    return reject(bridgeError("webfront.disconnected", "The host closed the view"));
                if (signal?.aborted)
                    return reject(signal.reason);
                if (!(timeout >= 0 && timeout <= longestDelay))
                    return reject(new RangeError("A call timeout is a number of milliseconds from 0 to 2147483647"));
                const id = ++this.#lastId;
                let timer;
                const settle = (outcome, value) => {
                    if (!this.#pending.delete(id))
                        return false;
                    clearTimeout(timer);
                    signal?.removeEventListener("abort", aborted);
                    outcome(value);
                    return true;
                };
                const abandon = reason => {
                    if (settle(reject, reason) && method === "tools/call")
                        this.#send({method: "notifications/cancelled", params: {requestId: id}});
                };
                const aborted = () => abandon(signal.reason);
                this.#pending.set(id, {resolve: value => settle(resolve, value), reject: error => settle(reject, error)});
                signal?.addEventListener("abort", aborted, {once: true});
                // A view never waits for ever: 0, which the window reads as no limit, is the default delay here.
                const delay = timeout || this.defaultTimeout || 30000;
                timer = setTimeout(() => abandon(bridgeError("webfront.timeout", `${method} was not answered after ${delay} ms`)), delay);
                try {
                    this.#send({id, method, params});
                } catch (error) {
                    settle(reject, error);
                }
            });
        }

        #receive(event) {
            const message = event.data;
            if (event.source !== parent || !message || message.jsonrpc !== "2.0" || this.#state === "closed")
                return;
            if (message.method === undefined) {
                const pending = this.#pending.get(message.id);  // none: a late answer, dropped
                if (message.error)
                    pending?.reject(bridgeError("webfront.error", message.error.message ?? "The host refused the request"));
                else
                    pending?.resolve(message.result);
                return;
            }
            const params = message.params ?? {};
            switch (message.method) {
            case "ui/notifications/host-context-changed":
                Object.assign(this.host.context, params);
                this.host.emit("context", this.host.context);
                break;
            case "ui/notifications/tool-input-partial":
                this.host.emit("inputpartial", params.arguments);
                break;
            case "ui/notifications/tool-input":
                this.host.emit("input", params.arguments);
                break;
            case "ui/notifications/tool-result":
                this.host.emit("result", params);
                break;
            case "ui/notifications/tool-cancelled":
                this.host.emit("cancel", params);
                break;
            case "ping":
                this.#send({id: message.id, result: {}});
                break;
            case "ui/resource-teardown": {
                const abandoned = [...this.#pending.values()];
                for (const pending of abandoned)
                    pending.reject(bridgeError("webfront.disconnected", "The host closed the view"));
                this.#state = "closed";
                this.host.emit("teardown", params);
                this.#send({id: message.id, result: {}});
                break;
            }
            default:
                if (message.id !== undefined)
                    this.#send({id: message.id, error: {code: -32601, message: "Method not found"}});
            }
        }

        list(items) {
            return new WebFrontList(items);
        }

        cppFunction(name, options = {}) {
            return async (...args) => {
                if (this.#state !== "linked")
                    throw bridgeError("webfront.disconnected", "WebFront bridge is not connected");
                const tool = tools.get(name);
                if (!tool)
                    throw bridgeError("webfront.notFound", `The view has no tool named ${name}`);
                if (args.length !== (tool.in === null ? 0 : 1))
                    throw bridgeError("webfront.malformed", `${name} takes ${tool.in === null ? "no argument" : "one argument"}`);
                const input = tool.in === null ? {} : encode(args[0], tool.in, name);
                const result = await this.request("tools/call", {name, arguments: input},
                    {signal: options.signal, timeout: options.timeout ?? this.defaultTimeout});
                return resultValue(name, result);
            };
        }

        /// A view has no stream: the first `next()` rejects.
        cppStream(name) {
            return () => ({
                next: () => Promise.reject(bridgeError("webfront.unsupported", `${name}: an MCP view has no stream`)),
                return: value => Promise.resolve({value, done: true}),
                [Symbol.asyncIterator]() { return this; },
            });
        }
    }

    global.webFront = new WebFrontView();
})(globalThis);
