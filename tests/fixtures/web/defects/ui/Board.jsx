import { useEffect, useState } from 'react';

export function Board({ items, id, open }) {
    const [count, setCount] = useState(0);
    if (open) {
        useState(1);
    }
    useEffect(() => {
        setCount(count + id);
    }, [id]);
    useEffect(async () => {
        await fetch('/a');
    }, []);
    const Row = ({ label }) => <li>{label}</li>;
    return (
        <ul>
            {items.map((item) => <Row label={item} />)}
            {items.map((item, i) => <Row key={i} label={item} />)}
        </ul>
    );
}

export function useLate(value) {
    if (!value) return null;
    const [state] = useState(value);
    return state;
}
