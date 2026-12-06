// The accessibility tree of a document for the `accessibility` operation of automation: roles, accessible names and states,
// computed from the DOM and its ARIA attributes. It follows the main rules of the ARIA and HTML mappings; it is not what the
// engine hands to the platform's assistive technologies, which no page can read (docs/ACCESSIBILITY.md).

const inputRoles = {button: 'button', submit: 'button', reset: 'button', image: 'button', checkbox: 'checkbox', radio: 'radio',
    range: 'slider', number: 'spinbutton', search: 'searchbox', email: 'textbox', tel: 'textbox', text: 'textbox', url: 'textbox',
    password: 'textbox'};
const tagRoles = {article: 'article', aside: 'complementary', button: 'button', canvas: 'canvas', dialog: 'dialog', fieldset: 'group',
    footer: 'contentinfo', form: 'form', h1: 'heading', h2: 'heading', h3: 'heading', h4: 'heading', h5: 'heading', h6: 'heading',
    header: 'banner', hr: 'separator', iframe: 'frame', img: 'img', li: 'listitem', main: 'main', menu: 'list', nav: 'navigation',
    ol: 'list', optgroup: 'group', option: 'option', output: 'status', progress: 'progressbar', summary: 'button', svg: 'img',
    table: 'table', td: 'cell', textarea: 'textbox', th: 'columnheader', tr: 'row', ul: 'list'};
// The roles whose name is their content.
const nameFromContent = new Set(['button', 'cell', 'checkbox', 'columnheader', 'heading', 'link', 'menuitem', 'menuitemcheckbox',
    'menuitemradio', 'option', 'radio', 'rowheader', 'switch', 'tab', 'tooltip', 'treeitem']);
// The roles whose children ARIA makes presentational: they are part of the name only.
const leaves = new Set(['button', 'checkbox', 'img', 'radio', 'separator', 'slider', 'switch', 'progressbar']);
const skipped = new Set(['script', 'style', 'template', 'noscript', 'head']);

export const treeLimits = {nodes: 300, name: 160, bytes: 30000};

// An editable region's root: what a person types into, reached as one control.
const editingHost = element => element.isContentEditable && !element.parentElement?.isContentEditable;

export function roleOf(element) {
    const explicit = element.getAttribute('role')?.trim().split(/\s+/)[0];
    if (explicit) return explicit;
    const tag = element.localName;
    if (tag === 'a' || tag === 'area') return element.hasAttribute('href') ? 'link' : '';
    if (tag === 'input') return element.type === 'hidden' ? '' : inputRoles[element.type] ?? 'textbox';
    if (tag === 'select') return element.multiple || element.size > 1 ? 'listbox' : 'combobox';
    if (tag === 'img' && element.getAttribute('alt') === '') return '';
    if (tag === 'section') return element.hasAttribute('aria-label') || element.hasAttribute('aria-labelledby') ? 'region' : '';
    return tagRoles[tag] ?? '';
}

const hidden = (element, view) => {
    if (skipped.has(element.localName) || element.hidden || element.getAttribute('aria-hidden') === 'true') return true;
    const style = view?.getComputedStyle(element);
    return style?.display === 'none';
};
const invisible = (element, view) => view?.getComputedStyle(element).visibility === 'hidden';
const clean = text => String(text ?? '').replace(/\s+/g, ' ').trim();

// Whether a node is, or is inside, an editable region: what it holds was typed. Read from the attributes too, since an
// engine may not call an element that is not rendered editable.
const typed = element => {
    const editor = element.closest('[contenteditable]');
    return element.isContentEditable || Boolean(editor && editor.getAttribute('contenteditable').toLowerCase() !== 'false');
};
// Whether an element is hidden by itself or by an ancestor.
const concealed = (element, view) => {
    if (invisible(element, view)) return true;
    for (let node = element; node; node = node.parentElement) if (hidden(node, view)) return true;
    return false;
};

// The text of a subtree as a name gives it (accname): images by their alt, controls' values and editable regions, which
// hold what a person typed, never read. Hidden parts are left out, unless `whole`: the subtree of a hidden element that
// names another one (aria-labelledby, label) is read entirely.
function contentText(node, view, whole, depth = 0) {
    if (node.nodeType === 3) return !whole && node.parentElement && invisible(node.parentElement, view) ? '' : node.textContent;
    if (node.nodeType !== 1 || depth > 20 || skipped.has(node.localName) || (!whole && hidden(node, view))) return '';
    // An aria-label is what the author wrote; at the root it counts only for an element that names another one (below).
    const label = node.getAttribute('aria-label')?.trim();
    if (depth && label && (whole || !invisible(node, view))) return ` ${label} `;
    if (typed(node)) return '';
    if (node.localName === 'img') return ` ${node.getAttribute('alt') ?? ''} `;
    if (['input', 'select', 'textarea'].includes(node.localName)) return '';
    const text = [...node.childNodes].map(child => contentText(child, view, whole, depth + 1)).join('');
    return depth && view?.getComputedStyle(node).display !== 'inline' ? ` ${text} ` : text;
}

// What an element that names another one gives: its aria-label, else its text, else its title.
function referencedText(target, view) {
    const label = target.getAttribute('aria-label')?.trim();
    if (label) return label;
    if (target.localName === 'input' && ['button', 'submit', 'reset'].includes(target.type)) return target.value;
    return clean(contentText(target, view, concealed(target, view))) || (target.getAttribute('title') ?? '');
}

export function nameOf(element, role = roleOf(element), view = element.ownerDocument.defaultView) {
    const page = element.ownerDocument;
    const referenced = clean((element.getAttribute('aria-labelledby') ?? '').split(/\s+/).filter(Boolean)
        .map(id => page.getElementById(id)).filter(Boolean).map(target => referencedText(target, view)).join(' '));
    if (referenced) return referenced;
    const label = clean(element.getAttribute('aria-label'));
    if (label) return label;
    const tag = element.localName;
    if (tag === 'img' || tag === 'area' || element.type === 'image') return clean(element.getAttribute('alt') || element.getAttribute('title'));
    // The value of a button is its label; the value of any other control is what the user typed and is never reported.
    if (tag === 'input' && ['button', 'submit', 'reset'].includes(element.type))
        return clean(element.value || {submit: 'Submit', reset: 'Reset'}[element.type] || element.title);
    const labels = clean([...element.labels ?? []].map(item => referencedText(item, view)).join(' '));
    if (labels) return labels;
    const caption = {fieldset: 'legend', table: 'caption', figure: 'figcaption', svg: 'title'}[tag];
    const captioned = caption && [...element.children].find(child => child.localName === caption);
    if (captioned) return clean(contentText(captioned, view, false));
    if (tag === 'iframe') return clean(element.getAttribute('title'));
    if (nameFromContent.has(role)) {
        const text = clean(contentText(element, view, false));
        if (text) return text;
    }
    return clean(element.getAttribute('title') || element.getAttribute('placeholder'));
}

function statesOf(element, role) {
    const states = [];
    if (element.disabled || element.getAttribute('aria-disabled') === 'true') states.push('disabled');
    if (role === 'checkbox' || role === 'radio' || role === 'switch') {
        const checked = element.getAttribute('aria-checked') ?? String(Boolean(element.checked));
        states.push(checked === 'mixed' ? 'checked=mixed' : checked === 'true' ? 'checked' : 'unchecked');
    }
    for (const name of ['expanded', 'pressed', 'selected']) {
        const value = element.getAttribute(`aria-${name}`);
        if (value !== null) states.push(`${name}=${value}`);
    }
    // A native option has no attribute for it: the property is what was chosen.
    if (element.localName === 'option' && !element.hasAttribute('aria-selected')) states.push(`selected=${element.selected}`);
    if (role === 'heading') states.push(`level=${element.getAttribute('aria-level') ?? (/^h[1-6]$/.test(element.localName) ? element.localName[1] : 2)}`);
    if (element.required || element.getAttribute('aria-required') === 'true') states.push('required');
    if (element.readOnly) states.push('readonly');
    if ((editingHost(element) && !element.hasAttribute('tabindex'))
        || (element.matches('a[href],button,input,select,textarea,summary,[tabindex]') && element.tabIndex >= 0 && !element.disabled)) states.push('focusable');
    if (element.ownerDocument.activeElement === element && element !== element.ownerDocument.body) states.push('focused');
    const live = element.getAttribute('aria-live');
    if (live && live !== 'off') states.push(`live=${live}`);
    return states;
}

/**
 * The tree of `page` as a list in document order: {depth, role, name, id?, states?}. Elements without a role or a name are
 * left out and their children take their depth; text outside a named node is a node of role "text". `clip(text, length)`
 * cuts a string; the list stops at `limits.nodes` nodes, and `truncated` then says so.
 */
export function accessibilityTree(page, {limits = treeLimits, clip = (text, length) => text.slice(0, length)} = {}) {
    const view = page.defaultView;
    const nodes = [];
    let truncated = false;
    const field = (text, length) => {
        truncated ||= text.length > length;
        return clip(text, length);
    };
    const add = node => {
        if (nodes.length >= limits.nodes) { truncated = true; return false; }
        nodes.push(node);
        return true;
    };
    // Adds the node of an element when it has one; false when the list is full.
    const describe = (element, depth) => {
        let role = roleOf(element);
        if (role === 'presentation' || role === 'none') role = '';
        // An edit field without a role of its own is still a control.
        if (!role && editingHost(element)) role = 'textbox';
        const shown = !invisible(element, view) && (role || element.hasAttribute('aria-label') || element.hasAttribute('aria-labelledby')
            || element.hasAttribute('aria-live') || element.matches('[tabindex]'));
        const name = nameOf(element, role, view);
        if (shown) {
            const states = statesOf(element, role);
            if (!add({depth, role: field(role || 'generic', 64), name: field(name, limits.name),
                ...(element.id ? {id: field(element.id, 256)} : {}), ...(states.length ? {states} : {})})) return null;
        }
        return {role, shown: Boolean(shown)};
    };
    const walk = (parent, depth, named) => {
        for (const child of parent.childNodes) {
            if (truncated && nodes.length >= limits.nodes) return;
            if (child.nodeType === 3) {
                const text = clean(child.textContent);
                // What a name already says is not said twice.
                if (text && !named && !invisible(parent, view)) add({depth, role: 'text', name: field(text, limits.name)});
                continue;
            }
            if (child.nodeType !== 1 || hidden(child, view)) continue;
            const described = describe(child, depth);
            if (!described) return;
            const {role, shown} = described;
            // What a person typed is not exported: an editable control is listed, its content is not.
            if (typed(child)) continue;
            if (child.localName === 'textarea' || leaves.has(role)) continue;  // a textarea's text is its value
            walk(child, depth + (shown ? 1 : 0), named || (shown && nameFromContent.has(role)));
        }
    };
    if (page.body && !hidden(page.body, view)) {
        if (typed(page.body)) describe(page.body, 0);
        else walk(page.body, 0, false);
    }
    return {nodes, truncated};
}
