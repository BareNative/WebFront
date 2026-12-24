// Runs the shared specs in the main document of a direct view (ADR-017). `wf test` runs them in a frame of the developer
// environment, which gets no channel: the page below is the runner instead, and C++ (DirectSuite.hpp) prints its report.
import {skipped} from './skipped.mjs';

// A connection of the runner's own: the specs count the calls that wait on `webFront`.
let reports;
const call = (name, ...args) => reports.cppFunction(name)(...args);
const clip = value => String(value ?? '').slice(0, 4096);
const problem = ({message, stack}) => `  ${clip(message)}\n${clip(stack).split('\n').slice(0, 6).map(line => `    ${line}`).join('\n')}`;
const lines = [];
const counts = {passed: 0, failed: 0, pending: 0, excluded: 0};

const used = new Set();
/** The reason why a spec does not run here, or undefined. A name of the list stands for a suite or for one spec. */
function reasonOf(name) {
    const entry = Object.keys(skipped).find(prefix => name === prefix || name.startsWith(`${prefix} `));
    if (entry) used.add(entry);
    return entry && skipped[entry];
}

try {
    reports = new WebFrontBridge();
    await reports.ready;
    await webFront.ready;
    const {channel, socket} = webFront;
    if (!channel || socket instanceof WebSocket) throw new Error('This page has no direct channel: its bridge is a WebSocket');
    beforeEach(() => jasmine.addAsyncMatchers({toBeAccessible: () => ({
        async compare(target) {
            const {violations} = await axe.run(target, {runOnly: {type: 'tag', values: ['wcag2a', 'wcag2aa', 'wcag21a', 'wcag21aa']}});
            return {pass: !violations.length, message: violations.map(({id, help}) => `${id}: ${help}`).join('\n')};
        },
    })}));
    const env = jasmine.getEnv();
    env.configure({random: false, specFilter: spec => !reasonOf(spec.getFullName())});
    env.addReporter({
        specStarted: ({fullName}) => { call('direct.stage', clip(fullName)).catch(() => {}); },
        specDone({fullName, status, failedExpectations, pendingReason}) {
            ++counts[status];
            if (status === 'failed') lines.push(`FAIL ${fullName}`, ...failedExpectations.map(problem));
            if (status === 'pending') lines.push(`PENDING ${fullName}: ${pendingReason}`);
        },
        suiteDone({fullName, failedExpectations}) {
            if (failedExpectations?.length) lines.push(`FAIL ${fullName} (suite)`, ...failedExpectations.map(problem));
        },
        async jasmineDone({overallStatus, failedExpectations, totalTime}) {
            if (failedExpectations?.length) lines.push('Failures outside the specs:', ...failedExpectations.map(problem));
            // A name that matches nothing is a spec that was renamed or removed: it would hide what it no longer describes.
            const stale = Object.keys(skipped).filter(name => !used.has(name));
            if (stale.length) lines.push(`FAIL skipped.mjs names no spec: ${stale.join('; ')}`);
            // Specs are "incomplete" for Jasmine as soon as one is filtered out: the counts decide, and a pending one fails as
            // it does under `wf test`.
            const passed = overallStatus !== 'failed' && counts.passed > 0 && !counts.failed && !counts.pending && !stale.length;
            lines.unshift(`${passed ? 'PASSED' : 'FAILED'}: ${counts.passed} passed, ${counts.failed} failed, ${counts.pending} pending, `
                + `${counts.excluded} not run over a direct view (${totalTime} ms, jasmine-core ${jasmine.version}, ${location.origin})`);
            await call('direct.finished', passed, lines.join('\n'));
        },
    });
    await import('./app.js');
    await env.execute();
} catch (error) {
    await call('direct.finished', false, `The specs did not run: ${error?.message}\n${error?.stack ?? ''}`);
}
