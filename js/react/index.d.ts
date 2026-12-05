import type {HTMLAttributes, ReactElement} from 'react';
import type {Store} from '@webfront/store';
export type {Store};
export {createStore} from '@webfront/store';
export declare function useStore<T>(store: Store<T>): T;
export interface DomInterpreter {
    island(name: string, element: HTMLElement): () => void;
}
export type IslandProps = Omit<HTMLAttributes<HTMLDivElement>, 'children' | 'dangerouslySetInnerHTML'> & {
    dom: DomInterpreter;
    name: string;
    children?: never;
    dangerouslySetInnerHTML?: never;
};
export declare function Island(props: IslandProps): ReactElement;
