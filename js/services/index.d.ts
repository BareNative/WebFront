export interface MenuItem {
    /** Names the item for the handler; unique in its menu, required unless it is a separator or has `items`. */
    id?: string;
    label?: string;
    /** For example "Ctrl+S", "CmdOrCtrl+Shift+Q" or "F5". */
    shortcut?: string;
    enabled?: boolean;
    checkable?: boolean;
    checked?: boolean;
    separator?: boolean;
    items?: readonly MenuItem[];
}
export interface WindowPlacement {
    /** Absent where the system does not tell the position of a window (Wayland). */
    x?: number;
    y?: number;
    width: number;
    height: number;
    maximized: boolean;
    fullscreen: boolean;
    minimized: boolean;
}
export interface ScreenArea {
    x: number;
    y: number;
    width: number;
    height: number;
}
export type WindowFeature =
    | 'position' | 'size' | 'maximize' | 'fullscreen' | 'minimize' | 'alwaysOnTop' | 'minimumSize' | 'menu' | 'contextMenu' | 'tray' | 'globalShortcuts'
    | 'title' | 'screens' | 'fileDialogs';
export type MenuSource = 'application' | 'context' | 'tray' | 'global';
/** A shortcut delivered whichever program has the keyboard, written as a menu shortcut ("CmdOrCtrl+Shift+K"). */
export interface GlobalShortcut {
    id: string;
    shortcut: string;
}
/** Every call rejects with a `window.*` error code: `window.unsupported`, `window.notEmbedded`, `window.invalid`... */
export interface WindowService {
    features(): Promise<WindowFeature[]>;
    placement(): Promise<WindowPlacement>;
    move(x: number, y: number): Promise<void>;
    resize(width: number, height: number): Promise<void>;
    maximize(on?: boolean): Promise<void>;
    fullscreen(on?: boolean): Promise<void>;
    minimize(): Promise<void>;
    setAlwaysOnTop(on?: boolean): Promise<void>;
    setMinimumSize(width: number, height: number): Promise<void>;
    /**
     * The part of each screen windows may use, in the units of placement() and move(): a position inside an area places
     * the window on that screen. `window.unsupported` under Wayland.
     */
    screens(): Promise<ScreenArea[]>;
    /** The title of the window as the system holds it. */
    title(): Promise<string>;
    /** `window.invalid` for a title with a control character, longer than 1024 bytes of UTF-8 or that is not well formed. */
    setTitle(title: string): Promise<void>;
    /**
     * Opens a page of the application (a reference under its origin, never a URL) in a window of its own, or brings the
     * window already showing it to the front. `window.unsupported` where the frontend has one window only. A `satellite`
     * stays above the first window, and the shortcuts of the application menu answer while it has the keyboard.
     */
    openWindow(page: string, options?: {title?: string; width?: number; height?: number; rememberAs?: string; satellite?: boolean}): Promise<void>;
    /** Closes the window showing `page`; false when none is open. */
    closeWindow(page: string): Promise<boolean>;
    /**
     * Tells the page of each secondary window that closes from now on; resolves with the function that stops it. A
     * registration that resolved is kept across a reconnection. One still pending when the connection is lost rejects, as
     * any call in flight does, and is not kept: register again.
     */
    onWindowClosed(handler: (page: string) => void): Promise<() => void>;
    /** Replaces the application menu; an empty one removes it. */
    setMenu(items: readonly MenuItem[], onSelect?: (id: string) => void): Promise<void>;
    setTray(tray: {title?: string; tooltip?: string; menu?: readonly MenuItem[]}, onSelect?: (id: string) => void): Promise<void>;
    removeTray(): Promise<void>;
    /** `window.unsupported` under Wayland; `window.failed` when another program holds a shortcut. */
    setGlobalShortcuts(shortcuts: readonly GlobalShortcut[], onPress?: (id: string) => void): Promise<void>;
    contextMenu(items: readonly MenuItem[], x: number, y: number): Promise<string | null>;
    activate(source: MenuSource, id: string): Promise<void>;
    dispose(): void;
}
export declare function windowService(options?: {bridge?: unknown; target?: object}): WindowService;
/**
 * What the page keeps between sessions, in a file of the application: the same in every frontend and at every port, which
 * `localStorage` is not. Every call rejects with a `preferences.*` error code: `preferences.notEmbedded` for a page opened
 * in another browser (unless the application admits it), `preferences.invalid` (a key that is not one line of 1 to 128
 * bytes), `preferences.full` (a value over 64 KiB, more than 1024 keys or 1 MiB in all), `preferences.unavailable`,
 * `preferences.failed`. No place for a secret: the user's other programs read the file.
 */
export interface PreferencesService {
    /** The value kept under `key`, or `fallback` when none is. */
    get<Value = unknown>(key: string, fallback?: Value): Promise<Value | undefined>;
    /** Keeps a value that JSON carries; throws a TypeError for one it does not (a function, `undefined`). */
    set(key: string, value: unknown): Promise<void>;
    remove(key: string): Promise<void>;
    clear(): Promise<void>;
    all(): Promise<Record<string, unknown>>;
    /**
     * Calls `handler` for each change this page did not make, in the order of the changes: another page, another window or
     * C++. `value` is undefined when the key was removed. A change that a later one of this page replaced is not told.
     */
    watch(handler: (key: string, value: unknown) => void): PreferencesWatch;
}
/** Stops the watch it comes from. */
export interface PreferencesWatch {
    (): void;
    /** Settles once the page is told of the changes: what is read after it misses none. Rejects as every call does. */
    readonly ready: Promise<void>;
}
export declare function preferences(options?: {bridge?: unknown; target?: object}): PreferencesService;
/** The services of this package, by name. */
export declare const services: Readonly<{window: typeof windowService; preferences: typeof preferences}>;
/** Proves that the package was installed, resolved and bundled: returns its own name. */
export declare function selfTest(): '@webfront/services';
