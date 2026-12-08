import React, {StrictMode} from 'react';
import {createRoot} from 'react-dom/client';
import {createStore} from '@webfront/react';
// The component has its own module: `wf dev` replaces it in place (Fast Refresh), keeping the store and the connection.
import {Life, type Board} from './Life';
// The optional interpreter is served by WebFront, not bundled into the adapter.
const interpreterUrl = '/webfront-dom.mjs';

declare const webFront: {
    ready: Promise<void>;
    reconnect: unknown;
    onDisconnect(handler: () => void): () => void;
    onReconnect(handler: () => void): () => void;
    cppFunction(name: string): (...args: unknown[]) => Promise<unknown>;
};
async function main() {
    const {installDomInterpreter} = await import(interpreterUrl);
    const dom = installDomInterpreter(webFront);
    const store = createStore<Board>('life', [new Uint8Array(128), 0, 0]);
    const toggle = (index: number) => void webFront.cppFunction('life.react.toggle')(index).catch(showError);
    function showError(error: unknown) { document.getElementById('error')!.textContent = String(error); }
    const board = {dom, store, toggle};
    const root = createRoot(document.getElementById('root')!);
    try {
        root.render(<StrictMode><Life {...board} started={false}/></StrictMode>);
        // Wait for the committed Island before lending it to C++; store reception is already installed.
        const deadline = performance.now() + 5000;
        while (!document.querySelector('[data-testid="cpp-panel"]')) {
            if (performance.now() >= deadline) throw new Error('Life panel did not mount within 5 seconds');
            await new Promise(resolve => setTimeout(resolve, 16));
        }
        await dom.connect();
        await webFront.cppFunction('life.react.start')();
        // Survive a lost connection: keep what the page showed then, and hand it to the new C++ session.
        let kept: Board | null = null;
        webFront.reconnect = true;
        webFront.onDisconnect(() => { kept ??= store.getSnapshot(); });
        webFront.onReconnect(() => void (async () => {
            const [cells, generation] = kept ?? store.getSnapshot();
            await dom.connect();
            await webFront.cppFunction('life.react.start')();
            await webFront.cppFunction('life.react.restore')(cells, generation);
            kept = null;
        })().catch(showError));
        root.render(<StrictMode><Life {...board} started={true}/></StrictMode>);
    } catch (error) {
        root.unmount();
        store.dispose();
        throw error;
    }
}
void main().catch(error => { document.body.textContent = String(error); });
