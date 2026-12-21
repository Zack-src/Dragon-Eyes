export async function slow(ids, api) {
    const users = [];
    for (const id of ids) {
        const user = await api.getUser(id);
        users.push(user);
    }
    return users;
}

export async function ordered(ids, api, client, reader, cursors) {
    const pages = [];
    let cursor = null;
    for (const id of ids) {
        const page = await api.getPage(id, cursor);
        cursor = page.next;
    }
    for (const id of ids) {
        const page = await api.getPage(id, pages);
        pages.push(page);
    }
    for (const id of ids) await api.saveUser(id);
    for (const id of ids) await client.findUser(id);
    for (const id of ids) {
        const found = await api.findUser(id);
        if (found) return found;
    }
    for (const attempt of cursors) await reader.read();
    // Le serveur limite le débit : un appel à la fois.
    for (const id of ids) pages.push(await api.getUser(id));
    return cursor;
}
