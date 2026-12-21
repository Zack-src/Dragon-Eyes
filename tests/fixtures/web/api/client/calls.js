import {apiFetch, postJson} from "./http.js";

// Ce que le serveur attend.
export const list = () => apiFetch("/api/users");
export const rename = (id, username) =>
    apiFetch(`/api/users/${id}/name`, {method: "PATCH", body: JSON.stringify({username})});
export const daily = () => postJson("/api/reports/daily", {});
export const weekly = () => postJson("/api/reports/weekly", {});
export const login = (username, password) => postJson("/api/login", {username, password});

// Adresses qu'on ne peut pas juger.
export const computed = (kind) => apiFetch(`/api/users/${kind}`);
export const remote = () => fetch("https://example.org/api/nothing");
export const other = (host) => fetch(`${host}/api/v1/dags`);
export const unknownPrefix = () => apiFetch("/assets/logo.svg");
