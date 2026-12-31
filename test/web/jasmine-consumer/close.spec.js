// The window closes while a spec is running: no result can be reported, and that must fail even if the application
// itself exits successfully.
describe('A window closed mid-run', () => {
    it('never reaches jasmineDone', async () => {
        const asked = Date.now();
        window.close();
        await new Promise(resolve => setTimeout(resolve, 4000));
        // Too late, and the case fails whatever follows (#1295). The page then waits for the window to close, or not, which tells a
        // slow closing from a lost one.
        await webFront.cppFunction('consumer.stillRuns')(asked);
        await new Promise(resolve => setTimeout(resolve, 10000));
    }, 20000);
});
