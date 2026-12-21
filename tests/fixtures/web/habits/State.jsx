import {useState} from 'react';

export function Mutating({rows}) {
    const [items, setItems] = useState([]);
    const add = (item) => {
        items.push(item);
        setItems([...items]);
    };
    return <ul onClick={add}>{rows.sort().map((row) => <li key={row}>{row}</li>)}</ul>;
}

export function Copying({rows, history, outRef}) {
    const [items, setItems] = useState([]);
    const [router] = useState(() => createRouter());
    const add = (item) => {
        const next = [...items];
        next.push(item);
        setItems(next);
        router.push('/');
        history.push('/');
        outRef.current.push(item);
    };
    const local = (items) => items.sort();
    return <ul onClick={add}>{[...rows].sort().map(local)}{rows.slice().reverse()}</ul>;
}
