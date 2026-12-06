// @webfront/services is resolved from the exact archive that wf installed from the local registry (#461): it is installed,
// resolved by the bundler and runs in the page, with no resource added to the core. The window service is exercised here
// against a stand-in for the bridge; the engines' lifecycle tests drive its C++ side in real windows.
import {services, selfTest, windowService} from '@webfront/services';

function fakeBridge(answers = {}) {
    const calls = [];
    return {
        calls,
        cppFunction: name => async (...values) => {
            const short = name.replace('webfront.services.window.', '');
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
        expect(Object.keys(services)).toEqual(['window']);
        expect(Object.isFrozen(services)).toBeTrue();
    });

    it('sends a menu tree as flat entries and gives selections to its handler', async () => {
        const bridge = fakeBridge(), target = {}, selected = [];
        const view = windowService({bridge, target});
        await view.setMenu([{label: 'File', items: [{id: 'save', label: 'Save', shortcut: 'Ctrl+S'}, {separator: true},
            {id: 'wrap', label: 'Wrap', checked: true, enabled: false}]}], id => selected.push(id));
        expect(bridge.calls).toEqual([['setMenu', [[0, '', 'File', '', 0], [1, 'save', 'Save', 'Ctrl+S', 0],
            [1, '', '', '', 8], [1, 'wrap', 'Wrap', '', 7]]]]);
        target.webfrontWindowEvents('application', 'save', 0);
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

    it('keeps the handler of a later call when an earlier one is refused, and the former one when the later is', async () => {
        const answers = [], target = {}, selected = [];
        const bridge = {cppFunction: () => () => new Promise((resolve, reject) => answers.push({resolve, reject}))};
        const view = windowService({bridge, target});
        for (const source of ['setMenu', 'setTray']) {
            const set = name => source === 'setMenu' ? view.setMenu([], () => selected.push(name))
                : view.setTray({}, () => selected.push(name));
            const fire = () => target.webfrontWindowEvents(source === 'setMenu' ? 'application' : 'tray', 'x', 0);
            answers.length = 0;
            selected.length = 0;
            const first = set('first'), second = set('second');
            answers[0].reject(new Error('refused'));
            await expectAsync(first).toBeRejected();
            fire();
            answers[1].resolve();
            await second;
            const third = set('third'), fourth = set('fourth');
            answers[3].reject(new Error('refused'));
            await expectAsync(fourth).toBeRejected();
            fire();
            answers[2].reject(new Error('refused'));
            await expectAsync(third).toBeRejected();
            fire();
            expect(selected).toEqual(['second', 'third', 'second']);
        }
        view.dispose();
        await expectAsync(view.setMenu([])).toBeRejectedWithError(/disposed/);
        await expectAsync(view.contextMenu([{id: 'a', label: 'A'}], 0, 0)).toBeRejectedWithError(/disposed/);
        for (const call of [() => view.features(), () => view.placement(), () => view.move(1, 2), () => view.resize(3, 4),
                            () => view.maximize(), () => view.fullscreen(), () => view.minimize(), () => view.setAlwaysOnTop(),
                            () => view.setMinimumSize(1, 2), () => view.activate('application', 'a'), () => view.removeTray(),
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

    it('describes the placement, without a position where there is none', async () => {
        const view = windowService({bridge: fakeBridge({placement: [false, 0, 0, 640, 480, false, true, false]}), target: {}});
        expect(await view.placement()).toEqual({width: 640, height: 480, maximized: false, fullscreen: true, minimized: false});
        view.dispose();
    });
});
