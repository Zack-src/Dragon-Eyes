export function first(rows) {
    const v0 = rows.filter((r) => r.a0 > 0).map((r) => r.b + 0);
    const v1 = rows.filter((r) => r.a1 > 1).map((r) => r.b + 1);
    const v2 = rows.filter((r) => r.a2 > 2).map((r) => r.b + 2);
    const v3 = rows.filter((r) => r.a3 > 3).map((r) => r.b + 3);
    const v4 = rows.filter((r) => r.a4 > 4).map((r) => r.b + 4);
    const v5 = rows.filter((r) => r.a5 > 5).map((r) => r.b + 5);
    const v6 = rows.filter((r) => r.a6 > 6).map((r) => r.b + 6);
    const v7 = rows.filter((r) => r.a7 > 7).map((r) => r.b + 7);
    const v8 = rows.filter((r) => r.a8 > 8).map((r) => r.b + 8);
    const v9 = rows.filter((r) => r.a9 > 9).map((r) => r.b + 9);
    return v0;
}

export function outer(rows) {
    function inner() {
        const v0 = rows.filter((r) => r.a0 > 0).map((r) => r.b + 0);
        const v1 = rows.filter((r) => r.a1 > 1).map((r) => r.b + 1);
        const v2 = rows.filter((r) => r.a2 > 2).map((r) => r.b + 2);
        const v3 = rows.filter((r) => r.a3 > 3).map((r) => r.b + 3);
        const v4 = rows.filter((r) => r.a4 > 4).map((r) => r.b + 4);
        const v5 = rows.filter((r) => r.a5 > 5).map((r) => r.b + 5);
        const v6 = rows.filter((r) => r.a6 > 6).map((r) => r.b + 6);
        const v7 = rows.filter((r) => r.a7 > 7).map((r) => r.b + 7);
        const v8 = rows.filter((r) => r.a8 > 8).map((r) => r.b + 8);
        const v9 = rows.filter((r) => r.a9 > 9).map((r) => r.b + 9);
        return v0;
    }
    return inner();
}
