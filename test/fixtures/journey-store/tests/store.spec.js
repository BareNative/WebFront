// The store starter as wf create wrote it: its page renders each snapshot sent to the receiver "status" (what a C++
// webfront::store::Store calls), and its button reports a C++ function the application does not register.
describe('Store starter', () => {
    it('renders the initial value, then each snapshot', async () => {
        const root = document.body.appendChild(document.createElement('div'));
        root.id = 'root';
        await import('../ui/main.ts');
        const value = document.getElementById('value');
        expect(value.textContent).toBe('0: Nothing yet');
        globalThis.webfrontReactStores.status([1000, 'Counted by C++']);
        expect(value.textContent).toBe('1000: Counted by C++');
    });
});
