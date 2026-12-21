import {useEffect, useState} from "react";

export function Compare({ids, load}) {
    const [rows, setRows] = useState({});
    useEffect(() => {
        ids.forEach((id) => {
            load(id).then((found) => setRows((prev) => ({...prev, [id]: found})));
        });
    }, [ids, load]);
    return <p>{Object.keys(rows).length}</p>;
}
