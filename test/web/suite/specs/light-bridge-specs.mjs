// The C++ functions registered by a unit that includes only webfront/Bridge.hpp (test/unit/BridgeLightPage.cpp).
import {conditionMs} from './limits.mjs';

const call = name => webFront.cppFunction(name);

describe('Functions of a unit that includes only Bridge.hpp', () => {
    it('answer with numbers, texts and typed arrays', async () => {
        expect(await call('light.add')(2, 3)).toBe(5);
        expect(await call('light.echo')('hello')).toBe('echo:hello');
        const doubled = await call('light.doubles')(new Float64Array([1.5, -2]));
        expect(Array.from(doubled)).toEqual([3, -4]);
    });
    it('reject with the code of their failure, and with webfront.malformed for arguments they did not declare', async () => {
        await expectAsync(call('light.fail')(true)).toBeRejectedWith(jasmine.objectContaining({code: 'light:refused'}));
        await expectAsync(call('light.echo')(1)).toBeRejectedWith(jasmine.objectContaining({code: 'webfront.malformed'}));
    });
    it('call JavaScript, with and without a result', async () => {
        let printed;
        globalThis.lightPrint = text => { printed = text; };
        globalThis.lightName = question => `${question}:Ada`;
        try {
            await call('light.notify')('printed text');
            await call('light.ask')();
            const deadline = performance.now() + conditionMs;
            let answer = await call('light.answer')();
            while (answer === 'pending' && performance.now() < deadline)
                answer = await call('light.answer')();
            expect(answer).toBe('answered:who:Ada');
            expect(printed).toBe('printed text');
        } finally {
            delete globalThis.lightPrint;
            delete globalThis.lightName;
        }
    });
});
