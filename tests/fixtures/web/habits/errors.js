export function start(api, audio, show) {
    api.getUsers().then(show).catch(() => undefined);
    api.save().catch(() => {});
    void api.refresh().catch(() => null);
}

export async function quiet(api, audio, response, show) {
    // Sans réseau, la liste reste vide : rien à dire.
    api.getTags().then(show).catch(() => undefined);
    audio.play().catch(() => {});
    const body = await response.json().catch(() => null);
    const pending = api.getUsers();
    pending.catch(() => {});
    api.ping().catch(console.error);
    try {
        await api.create();
    } catch (error) {
        await api.remove().catch(() => undefined);
        throw error;
    }
    return [body, pending, await api.getMe().catch(() => null)];
}
