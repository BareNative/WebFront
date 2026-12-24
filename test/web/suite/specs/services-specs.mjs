// @webfront/services is resolved from the exact archive that wf installed from the local registry (#461): it is installed,
// resolved by the bundler and runs in the page, with no resource added to the core. The window service is exercised here
// against a stand-in for the bridge; the engines' lifecycle tests drive its C++ side in real windows.
import {preferences, services, selfTest, windowService} from '@webfront/services';

function fakeBridge(answers = {}) {
    const calls = [];
    return {
        calls,
        cppFunction: name => async (...values) => {
            const short = name.replace('webfront.services.window.', '').replace('webfront.services.preferences.', '');
            if (short === 'contract') return answers.contract ?? 1;
            calls.push([short, ...values]);
            const answer = answers[short];
            if (answer instanceof Error) throw answer;
            return answer;
        },
    };
}

describe('Optional @webfront/services package', () => {
    it('is bundled from the installed archive and runs in the page', () => {
        expect(selfTest()).toBe('@webfront/services');
        expect(Object.keys(services)).toEqual(['window', 'preferences']);
        expect(Object.isFrozen(services)).toBeTrue();
    });

    it('sends a menu tree as flat entries and gives selections to its handler', async () => {
        const bridge = fakeBridge(), target = {}, selected = [];
        const view = windowService({bridge, target});
        await view.setMenu([{label: 'File', items: [{id: 'save', label: 'Save', shortcut: 'Ctrl+S'}, {separator: true},
            {id: 'wrap', label: 'Wrap', checked: true, enabled: false}]}], id => selected.push(id));
        const generation = bridge.calls[0].at(-1);
        expect(generation).toBeGreaterThan(0);
        expect(bridge.calls).toEqual([['setMenu', [[0, '', 'File', '', 0], [1, 'save', 'Save', 'Ctrl+S', 0],
            [1, '', '', '', 8], [1, 'wrap', 'Wrap', '', 7]], generation]]);
        target.webfrontWindowEvents('application', 'save', generation);
        expect(selected).toEqual(['save']);
        expect(() => windowService({bridge, target})).toThrowError(/already in use/);
        view.dispose();
        expect('webfrontWindowEvents' in target).toBeFalse();
    });

    it('resolves a context menu with the choice, or null, and rejects with the service error', async () => {
        const target = {};
        const view = windowService({bridge: fakeBridge(), target});
        const first = view.contextMenu([{id: 'copy', label: 'Copy'}], 1.4, 2);
        const second = view.contextMenu([{id: 'copy', label: 'Copy'}], 1, 2);
        target.webfrontWindowEvents('context', '', 2);
        target.webfrontWindowEvents('context', 'copy', 1);
        expect(await first).toBe('copy');
        expect(await second).toBeNull();
        view.dispose();

        const refused = Object.assign(new Error('refused'), {code: 'window.notEmbedded'});
        const outsider = windowService({bridge: fakeBridge({contextMenu: refused}), target});
        await expectAsync(outsider.contextMenu([{id: 'a', label: 'A'}], 0, 0)).toBeRejectedWith(refused);
        outsider.dispose();
    });

    it('does not give a later instance the late answer of a disposed one', async () => {
        const target = {}, bridge = fakeBridge();
        const first = windowService({bridge, target});
        first.contextMenu([{id: 'a', label: 'A'}], 0, 0);
        await Promise.resolve();
        first.dispose();
        const second = windowService({bridge, target});
        const chosen = second.contextMenu([{id: 'b', label: 'B'}], 0, 0);
        await Promise.resolve();
        const [older, newer] = bridge.calls.map(call => call.at(-1));
        expect(newer).not.toBe(older);
        target.webfrontWindowEvents('context', 'a', older);
        target.webfrontWindowEvents('context', 'b', newer);
        expect(await chosen).toBe('b');
        second.dispose();
    });

    it('routes a selection to the menu it was made in, whatever calls are unanswered', async () => {
        const target = {}, selected = [], sent = [];
        const bridge = {cppFunction: name => (...values) => name.endsWith('.contract') ? Promise.resolve(1)
            : new Promise((resolve, reject) => sent.push({generation: values.at(-1), resolve, reject}))};
        const view = windowService({bridge, target});
        for (const source of ['setMenu', 'setTray']) {
            const set = name => source === 'setMenu' ? view.setMenu([], () => selected.push(name))
                : view.setTray({}, () => selected.push(name));
            const fire = (call, id = 'x') => target.webfrontWindowEvents(source === 'setMenu' ? 'application' : 'tray', id, call.generation);
            const outcome = async (promise, answer) => {
                answer();
                await promise.catch(() => {});
            };

            // A is installed; B is pending: a selection of A reaches A, one of B (C++ already shows it) reaches B.
            sent.length = 0;
            selected.length = 0;
            let a = set('A');
            await outcome(a, () => sent[0].resolve());
            const b = set('B');
            fire(sent[0]);
            fire(sent[1]);
            // B refused: A stays, B's late selection is dropped.
            await outcome(b, () => sent[1].reject(new Error('refused')));
            fire(sent[0]);
            fire(sent[1]);
            expect(selected).toEqual(['A', 'B', 'A']);

            // C accepted after A: a late selection of A is dropped, C's is delivered.
            selected.length = 0;
            sent.length = 0;
            a = set('A');
            await outcome(a, () => sent[0].resolve());
            const c = set('C');
            await outcome(c, () => sent[1].resolve());
            fire(sent[0]);
            fire(sent[1]);
            expect(selected).toEqual(['C']);

            // An older call answered after a newer one does not bring its menu back.
            selected.length = 0;
            sent.length = 0;
            const d = set('D'), e = set('E');
            await outcome(e, () => sent[1].resolve());
            await outcome(d, () => sent[0].resolve());
            fire(sent[0]);
            fire(sent[1]);
            expect(selected).toEqual(['E']);
        }
        view.dispose();
        await expectAsync(view.setMenu([])).toBeRejectedWithError(/disposed/);
        await expectAsync(view.contextMenu([{id: 'a', label: 'A'}], 0, 0)).toBeRejectedWithError(/disposed/);
        for (const call of [() => view.features(), () => view.placement(), () => view.move(1, 2), () => view.resize(3, 4),
                            () => view.maximize(), () => view.fullscreen(), () => view.minimize(), () => view.setAlwaysOnTop(),
                            () => view.setMinimumSize(1, 2), () => view.title(), () => view.screens(), () => view.setTitle('T'), () => view.openWindow('a.html'), () => view.closeWindow('a.html'), () => view.activate('application', 'a'), () => view.removeTray(),
                            () => view.setTray({})])
            await expectAsync(call()).toBeRejectedWithError(/disposed/);
    });

    it('does not send a context menu asked for just before it was disposed', async () => {
        const bridge = fakeBridge();
        const view = windowService({bridge, target: {}});
        const chosen = view.contextMenu([{id: 'a', label: 'A'}], 0, 0);
        view.dispose();
        expect(await chosen).toBeNull();
        expect(bridge.calls).toEqual([]);
    });

    it('reads and replaces the title of the window', async () => {
        const bridge = fakeBridge({title: 'Untitled'});
        const view = windowService({bridge, target: {}});
        expect(await view.title()).toBe('Untitled');
        await view.setTitle('blink.hex');
        expect(bridge.calls).toEqual([['title'], ['setTitle', 'blink.hex']]);
        view.dispose();
    });

    it('opens and closes a window of the application', async () => {
        const bridge = fakeBridge({closeWindow: true});
        const view = windowService({bridge, target: {}});
        await view.openWindow('scope.html', {title: 'Scope', width: 640.4});
        await view.openWindow('plain.html');
        await view.openWindow('probe.html', {satellite: true});
        expect(await view.closeWindow('scope.html')).toBeTrue();
        expect(bridge.calls).toEqual([['openWindow', 'scope.html', 'Scope', 640, 0, ''], ['openWindow', 'plain.html', '', 0, 0, ''],
            ['openSatellite', 'probe.html', '', 0, 0, ''],
            ['closeWindow', 'scope.html']]);
        view.dispose();
    });

    it('tells the windows that close to the handlers that asked, until they stop', async () => {
        const bridge = fakeBridge(), target = {}, closed = [];
        const view = windowService({bridge, target});
        const stop = await view.onWindowClosed(page => closed.push(page));
        await view.onWindowClosed(page => closed.push('again ' + page));
        expect(bridge.calls).toEqual([['watchWindows']]);
        target.webfrontWindowEvents('window', 'scope.html', 0);
        stop();
        target.webfrontWindowEvents('window', 'serial.html', 0);
        expect(closed).toEqual(['scope.html', 'again scope.html', 'again serial.html']);
        view.dispose();

        // The same function given twice is told twice, and each registration stops apart.
        const twice = windowService({bridge: fakeBridge(), target}), told = [];
        const same = page => told.push(page);
        const stopFirst = await twice.onWindowClosed(same);
        await twice.onWindowClosed(same);
        target.webfrontWindowEvents('window', 'a.html', 0);
        stopFirst();
        target.webfrontWindowEvents('window', 'b.html', 0);
        expect(told).toEqual(['a.html', 'a.html', 'b.html']);
        twice.dispose();

        // After a reconnection, C++ sees a new UI: the watch is asked again while a handler is registered.
        const again = fakeBridge();
        let reconnected = null, removed = false;
        again.onReconnect = handler => {
            reconnected = handler;
            return () => { removed = true; };
        };
        const kept = windowService({bridge: again, target: {}});
        reconnected();
        expect(again.calls).toEqual([]);
        await kept.onWindowClosed(() => {});
        reconnected();
        expect(again.calls).toEqual([['watchWindows'], ['watchWindows']]);
        kept.dispose();
        expect(removed).toBeTrue();

        // A watch still unanswered when the connection is lost: its failure neither removes the registration nor the watch
        // the reconnection made.
        const pendingCalls = [];
        let relinked = null;
        const lossy = {
            cppFunction: name => () => name.endsWith('.contract') ? Promise.resolve(1)
                : new Promise((resolve, reject) => pendingCalls.push({resolve, reject})),
            onReconnect: handler => {
                relinked = handler;
                return () => {};
            },
        };
        const reported = [];
        const lossyTarget = {reportError: error => reported.push(error.message)}, heard = [];
        const survivor = windowService({bridge: lossy, target: lossyTarget});
        const registered = survivor.onWindowClosed(page => heard.push(page));
        await Promise.resolve();
        relinked();
        pendingCalls[0].reject(new Error('disconnected'));
        await Promise.resolve();
        pendingCalls[1].resolve();
        await registered;
        expect(pendingCalls.length).toBe(2);
        // A handler that throws does not keep the next one from being told.
        await survivor.onWindowClosed(() => {
            throw new Error('refused by a handler');
        });
        await survivor.onWindowClosed(page => heard.push('next ' + page));
        expect(pendingCalls.length).toBe(2);
        lossyTarget.webfrontWindowEvents('window', 'c.html', 0);
        expect(heard).toEqual(['c.html', 'next c.html']);
        expect(reported).toEqual(['refused by a handler']);
        survivor.dispose();

        const refused = Object.assign(new Error('refused'), {code: 'window.notEmbedded'});
        const outsider = windowService({bridge: fakeBridge({watchWindows: refused}), target: {}});
        await expectAsync(outsider.onWindowClosed(() => {})).toBeRejectedWith(refused);
        outsider.dispose();
        await expectAsync(view.onWindowClosed(() => {})).toBeRejectedWithError(/disposed/);
    });

    it('lists the screens as areas', async () => {
        const view = windowService({bridge: fakeBridge({screens: [[0, 25, 1512, 950], [1512, 0, 2560, 1440]]}), target: {}});
        expect(await view.screens()).toEqual([{x: 0, y: 25, width: 1512, height: 950}, {x: 1512, y: 0, width: 2560, height: 1440}]);
        view.dispose();
    });

    it('describes the placement, without a position where there is none', async () => {
        const view = windowService({bridge: fakeBridge({placement: [false, 0, 0, 640, 480, false, true, false]}), target: {}});
        expect(await view.placement()).toEqual({width: 640, height: 480, maximized: false, fullscreen: true, minimized: false});
        view.dispose();
    });

    it('keeps preferences as JSON text and reads them back as values', async () => {
        const kept = new Map();
        const bridge = {
            cppFunction: name => async (...values) => {
                const short = name.replace('webfront.services.preferences.', '');
                if (short === 'set') return void kept.set(values[0], values[1]);
                if (short === 'get') return [kept.has(values[0]), kept.get(values[0]) ?? ''];
                if (short === 'remove') return void kept.delete(values[0]);
                if (short === 'clear') return void kept.clear();
                if (short === 'contract') return 1;
                return [...kept];
            },
        };
        const settings = preferences({bridge});
        expect(Object.isFrozen(settings)).toBeTrue();
        await settings.set('theme', 'dark');
        await settings.set('layout', {columns: [240, 0.6], collapsed: false});
        await settings.set('nothing', null);
        expect(kept.get('theme')).toBe('"dark"');
        expect(await settings.get('theme')).toBe('dark');
        expect(await settings.get('layout')).toEqual({columns: [240, 0.6], collapsed: false});
        expect(await settings.get('nothing', 'fallback')).toBeNull();
        expect(await settings.get('absent')).toBeUndefined();
        expect(await settings.get('absent', 7)).toBe(7);
        // What something else than set() kept is not JSON: it reads as absent.
        kept.set('foreign', 'not json');
        expect(await settings.get('foreign', 'fallback')).toBe('fallback');
        expect(await settings.all()).toEqual({theme: 'dark', layout: {columns: [240, 0.6], collapsed: false}, nothing: null});
        await expectAsync(settings.set('callback', () => 1)).toBeRejectedWithError(TypeError);
        await expectAsync(settings.set('undefined', undefined)).toBeRejectedWithError(TypeError);
        await settings.remove('theme');
        expect(await settings.get('theme')).toBeUndefined();
        await settings.clear();
        expect(await settings.all()).toEqual({});
        expect(() => preferences({bridge: null})).toThrowError(TypeError);
    });

    it('says once on the console that the page and the library do not go together', async () => {
        const said = spyOn(console, 'warn');
        const settle = () => new Promise(resolve => setTimeout(resolve, 0));
        const agreed = windowService({bridge: fakeBridge({title: 'T'}), target: {}});
        await agreed.title();
        await settle();
        expect(said).not.toHaveBeenCalled();
        agreed.dispose();

        const bridge = fakeBridge({title: 'T', contract: 7});
        const older = windowService({bridge, target: {}});
        expect(await older.title()).toBe('T');  // the call itself is answered as before
        await older.title();
        await settle();
        expect(said).toHaveBeenCalledOnceWith(jasmine.stringMatching(/expects contract 1 of webfront\.services\.window, the application answers 7\./));
        older.dispose();

        // A library without the function, and an application that lost its connection, which says nothing of the contract.
        said.calls.reset();
        for (const [code, times] of [['webfront.notFound', 1], ['webfront.disconnected', 0]]) {
            const failing = {cppFunction: () => async () => { throw Object.assign(new Error('failed'), {code}); }};
            await expectAsync(preferences({bridge: failing}).get('a')).toBeRejectedWithError('failed');
            await settle();
            expect(said).toHaveBeenCalledTimes(times);
            said.calls.reset();
        }
    });

    it('gives the refusals of the preferences service their code', async () => {
        const refusal = Object.assign(new Error('full'), {code: 'preferences.full'});
        const settings = preferences({bridge: fakeBridge({set: refusal, get: refusal})});
        await expectAsync(settings.set('layout', 1)).toBeRejectedWith(refusal);
        await expectAsync(settings.get('layout')).toBeRejectedWith(refusal);
    });
});
