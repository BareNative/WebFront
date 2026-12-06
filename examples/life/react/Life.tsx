import React, {useEffect, useRef, useState} from 'react';
import {Island, useStore, type DomInterpreter, type Store} from '@webfront/react';

// The live cells as bits, the generation and the population, published by C++.
export type Board = [Uint8Array, number, number];

export function Life({started, store, toggle, dom}: {
    started: boolean;
    store: Store<Board>;
    toggle: (index: number) => void;
    dom: DomInterpreter;
}) {
    const [cells, generation, population] = useStore(store);
    const [cursor, setCursor] = useState(0);
    // The live region speaks once the keyboard is used: the chosen cell and its state, again when C++ changes it.
    const [keyboard, setKeyboard] = useState(false);
    const alive = (cells[cursor >> 3] & (1 << (cursor & 7))) !== 0;
    const said = keyboard ? `Row ${(cursor >> 5) + 1}, column ${cursor % 32 + 1}: ${alive ? 'alive' : 'dead'}` : '';
    const canvas = useRef<HTMLCanvasElement>(null);
    useEffect(() => {
        const context = canvas.current!.getContext('2d')!;
        for (let i = 0; i < 1024; ++i) {
            context.fillStyle = cells[i >> 3] & (1 << (i & 7)) ? '#81efbd' : '#16362c';
            context.fillRect((i % 32) * 12, (i >> 5) * 12, 11, 11);
        }
        context.strokeStyle = '#ffd27d';
        context.strokeRect((cursor % 32) * 12 + .5, (cursor >> 5) * 12 + .5, 10, 10);
    }, [cells, cursor]);
    return <main style={{fontFamily: 'sans-serif', padding: 24, background: '#091d17', color: '#dcffed'}}>
        <h1>Game of Life · React + C++ island</h1>
        <p data-testid="react-status">Generation {generation} · {population} living cells</p>
        <canvas ref={canvas} width={384} height={384} role="application" tabIndex={0} aria-disabled={!started}
            aria-label="Game of Life board. Click a cell, or choose it with the arrow keys and toggle it with Space or Enter."
            onKeyDown={event => {
            if (event.ctrlKey || event.altKey || event.metaKey) return;
                const steps: Record<string, number[]> = {ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1]};
                if (Object.hasOwn(steps, event.key)) {
                    const [dx, dy] = steps[event.key];
                    setCursor(((cursor >> 5) + dy + 32) % 32 * 32 + (cursor % 32 + dx + 32) % 32);
                } else if (started && (event.key === ' ' || event.key === 'Enter')) toggle(cursor);
                else return;
                event.preventDefault();
                setKeyboard(true);
            }}
            onClick={event => {
                if (!started) return;
                const rect = event.currentTarget.getBoundingClientRect();
                const x = Math.floor((event.clientX - rect.left) * 32 / rect.width);
                const y = Math.floor((event.clientY - rect.top) * 32 / rect.height);
                toggle(y * 32 + x);
            }}/>
        <Island dom={dom} name="life-panel" data-testid="cpp-panel"/>
        <p role="status">{said}</p>
        <p id="error" role="alert"/>
    </main>;
}
