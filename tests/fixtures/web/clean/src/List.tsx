import type { ReactNode } from 'react';

interface Props {
    onSelect: (name: string) => void;
    pattern: RegExp;
}

export function List({ onSelect, pattern }: Props): ReactNode {
    return <button type="button" onClick={() => onSelect(pattern.source)}>ok</button>;
}
