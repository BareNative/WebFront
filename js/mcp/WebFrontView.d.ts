/** `webFront` in an MCP Apps view, from the declaration of the window: `(webFront as WebFrontInView<typeof webFront>).host`. */
export type WebFrontInView<T> = T & {readonly host: WebFrontViewHost};

/** What `webFront` adds in an MCP Apps view; `webFront.ready`, `cppFunction` and `list` are those of the window. */
export interface WebFrontViewHost {
    /** What the host declared at `ui/initialize`. */
    readonly capabilities: Record<string, unknown>;
    /** The display context (theme, displayMode, locale, containerDimensions...), kept up to date. */
    readonly context: Record<string, unknown>;
    readonly info: {name: string; version: string} | null;
    on(event: "context", handler: (context: Record<string, unknown>) => void): () => void;
    on(event: "input" | "inputpartial", handler: (input: Record<string, unknown>) => void): () => void;
    on(event: "result", handler: (result: Record<string, unknown>) => void): () => void;
    on(event: "cancel" | "teardown", handler: (params: {reason?: string}) => void): () => void;
    /** The value of a reported result, as `webFront.cppFunction(name)` would have returned it. */
    value(name: string, result: Record<string, unknown>): unknown;
    openLink(url: string): Promise<void>;
    sendMessage(text: string): Promise<void>;
    updateModelContext(context: {content?: unknown[]; structuredContent?: Record<string, unknown>}): Promise<void>;
    requestDisplayMode(mode: "inline" | "fullscreen" | "pip"): Promise<string>;
}
