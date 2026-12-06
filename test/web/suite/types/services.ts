// wf check: the declarations of @webfront/services, as installed from the registry.
import {services, selfTest, windowService} from '@webfront/services';
import type {MenuItem, WindowPlacement} from '@webfront/services';

const name: '@webfront/services' = selfTest();
const factory: typeof windowService = services.window;

async function use(): Promise<[WindowPlacement, string | null]> {
    const view = factory();
    const menu: MenuItem[] = [{id: 'save', label: 'Save', shortcut: 'CmdOrCtrl+S'}];
    await view.setMenu(menu, id => id.length);
    return [await view.placement(), await view.contextMenu(menu, 0, 0)];
}
export {name, use};
