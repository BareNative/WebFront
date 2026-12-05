export interface Readable<T> {
    /** Calls `run` with the current value, then with each new one. */
    subscribe(run: (value: T) => void): () => void;
}
export interface Store<T> {
    get(): T;
    getSnapshot(): T;
    /** Calls `listener` after each change; read the value with get(). */
    subscribe(listener: () => void): () => void;
    readonly readable: Readable<T>;
    dispose(): void;
}
export declare function createStore<T>(name: string, initialSnapshot: T, options?: {target?: typeof globalThis | Window}): Store<T>;
