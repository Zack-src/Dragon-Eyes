import React from 'react';
import { List } from '@/List';
import * as format from '~/format';
import Panel from './Panel.js';

const factory = (size: number) => function Sized() {
    return <span style={{ width: size }}>l'icône // pas un commentaire</span>;
};

export const App = () => {
    const onSelect = (name: string) => format.title(name);
    const Icon = factory(4);
    return (
        <Panel>
            {/* Une apostrophe dans un JSX ne doit rien avaler : l'été. */}
            <List onSelect={onSelect} pattern={/['"]http:/} />
            <Icon />
        </Panel>
    );
};
