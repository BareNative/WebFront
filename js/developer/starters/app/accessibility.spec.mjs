// The accessibility check of the interface, with axe-core (WCAG 2.1 levels A and AA): wf install jasmine-core axe-core,
// then wf test. A passing run is not a conformance statement: see docs/ACCESSIBILITY.md of WebFront.
describe('Accessibility', () => {
    let root;
    beforeAll(async () => {
        root = document.createElement('div');
        root.id = 'root';
        document.body.append(root);
        await import('./main');
        // The interface may render after its module ran.
        for (let attempt = 0; attempt < 200 && !root.querySelector('h1'); ++attempt) await new Promise(resolve => setTimeout(resolve, 10));
    });

    it('finds no violation in the interface', async () => {
        expect(root.querySelector('h1')).not.toBeNull();
        await expectAsync(document).toBeAccessible();
    });

    it('reports a button without an accessible name', async () => {
        const button = root.appendChild(document.createElement('button'));
        try { await expectAsync(button).not.toBeAccessible(); }
        finally { button.remove(); }
    });
});
