import { useCallback, useEffect, useState } from 'react';

export function useData(path: string) {
    const [data, setData] = useState(null);
    useEffect(() => {
        const controller = new AbortController();
        fetch(path, { signal: controller.signal }).then((value) => setData(value));
        return () => controller.abort();
    }, [path]);
    useEffect(() => {
        let ignore = false;
        fetch(path).then((value) => {
            if (!ignore) setData(value);
        });
        return () => { ignore = true; };
    }, [path]);
    useEffect(() => {
        // Une seule fois : rien ne peut se chevaucher.
        fetch('/config').then((value) => setData(value));
    }, []);
    useEffect(() => {
        // L'état est posé tout de suite ; l'attente ne sert qu'à autre chose.
        if (path) {
            confirm().then((ok) => ok && close());
        } else {
            setData(null);
        }
    }, [path]);
    const save = useCallback(async () => {
        setData(await fetch(path, { method: 'POST' }));
    }, [path]);
    return { data, save };
}
