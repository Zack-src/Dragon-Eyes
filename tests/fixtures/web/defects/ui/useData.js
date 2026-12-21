import { useCallback, useEffect, useState } from 'react';

export function useData(path) {
    const [data, setData] = useState(null);
    const reload = useCallback(async () => {
        setData(await (await fetch(path)).json());
    }, [path]);
    useEffect(() => { reload(); }, [reload]);
    return data;
}

export function useUser(id) {
    const [user, setUser] = useState(null);
    useEffect(() => {
        fetch(`/users/${id}`).then((response) => response.json()).then((value) => setUser(value));
    }, [id]);
    return user;
}
