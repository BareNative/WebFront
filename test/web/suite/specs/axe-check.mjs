// The accessibility check of the suite: the WCAG 2.1 A and AA rules that axe-core (locked, installed from the local
// registry) can decide, run in the window that holds the target. An automated check finds only part of what WCAG asks:
// see docs/ACCESSIBILITY.md.
import axe from 'axe-core';

export const wcagTags = ['wcag2a', 'wcag2aa', 'wcag21a', 'wcag21aa'];

/** The violations of `target` (a document or an element), one line each: rule and offending elements. */
export async function violationsOf(target) {
    const view = target.defaultView ?? target.ownerDocument.defaultView;
    if (!view.axe) view.eval(axe.source);
    const report = await view.axe.run(target, {runOnly: {type: 'tag', values: wcagTags}});
    return report.violations.map(rule => `${rule.id}: ${rule.nodes.map(node => node.target.join(' ')).join(', ')}`);
}
