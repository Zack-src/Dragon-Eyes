import { useCallback, useEffect, useRef, useState } from 'react';

const LIMIT = 3;

export function Board({ items, id, onPick, ...rest }) {
    const [count, setCount] = useState(0);
    const box = useRef(null);
    const pick = useCallback((item) => onPick(item, id), [onPick, id]);
    useEffect(() => {
        const next = (value) => value + LIMIT;
        setCount(next);
        box.current?.focus();
        return () => setCount(0);
    }, [items.length]);
    useEffect(() => {
        document.title = `${count}`;
        // eslint-disable-next-line react-hooks/exhaustive-deps
    }, []);
    const ids = items?.map(item => item.id);
    const button = () => <button type="button">{ids}</button>;
    if (!items) return null;
    return (
        <ul ref={box} {...rest}>
            {items.map((item) => <li key={item.id} onClick={() => pick(item)}>{item.name}</li>)}
            {items.map((item) => <li {...item} />)}
            {items.map((item) => item.id)}
            {button()}
        </ul>
    );
}
