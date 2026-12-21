import {apiLocation} from "./location.js";

export const postJson = (url, body) =>
    fetch(url, {method: "POST", body: JSON.stringify(body)});

export async function apiFetch(path, options = {}) {
    const response = await fetch(`${apiLocation()}${path}`, {...options});
    return response.json();
}
