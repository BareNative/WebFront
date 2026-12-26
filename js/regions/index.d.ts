export interface Region {
    x: number;
    y: number;
    width: number;
    height: number;
    /** `visual`: drawn, and takes no pointer; only for an element with `data-webfront-region-tag`. */
    kind: 'page' | 'scene' | 'visual';
    /** Of an element with `data-webfront-region-tag` only. */
    appearance?: RegionAppearance;
}

/** How an element looks, for an engine that draws under it. */
export interface RegionAppearance {
    /** The whole box of the element, before its ancestors and the viewport clip it. */
    x: number;
    y: number;
    width: number;
    height: number;
    /** Of the top left corner, in CSS pixels. */
    radius: number;
    /** With that of the ancestors, 0 to 1. */
    opacity: number;
    /** The value of `data-webfront-region-tag`, 256 bytes at most: the application's own. */
    tag: string;
}

export interface RegionDescription {
    viewportWidth: number;
    viewportHeight: number;
    /** An open menu or modal: the whole view is the page's. */
    modal: boolean;
    /** From the bottom to the top. */
    regions: Region[];
}

export interface CollectOptions {
    /** The elements of the page, `[data-webfront-region]` by default. */
    selector?: string;
    /** The menus and modals that take the whole view while they are shown. */
    modal?: string;
    viewport?: {offsetLeft: number; offsetTop: number; width: number; height: number} | null;
}

export function collectRegions(view?: Window, options?: CollectOptions): RegionDescription;

export interface RegionPublisher {
    /** Settles when the host accepted the page as the one of its view; rejects elsewhere, as in a system browser. */
    readonly ready: Promise<unknown>;
    refresh(): void;
    dispose(): void;
}

export interface RegionOptions extends CollectOptions {
    target?: Window;
    /** Measure at each frame while a CSS transition or animation runs, instead of at its end only. */
    follow?: 'animations';
    onError?: (error: unknown) => void;
}

export function publishRegions(
    webFront: {
        ready: PromiseLike<unknown>;
        cppFunction(name: string): (...args: any[]) => Promise<unknown>;
        /** Needed by a page that tags a region: without it, `onError` is told and nothing is published. */
        list?(items: Iterable<unknown>): unknown;
        onReconnect?(handler: () => void): () => void;
    },
    options?: RegionOptions): RegionPublisher;
