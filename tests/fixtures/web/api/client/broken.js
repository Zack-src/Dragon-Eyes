import {apiFetch, postJson} from "./http.js";

export const missing = () => apiFetch("/api/usres");
export const misspelled = () => postJson("/api/reports/monthly", {});
export const wrongMethod = (id) => apiFetch(`/api/users/${id}/name`, {method: "PUT"});
export const wrongFetch = () => fetch("/api/login");
export const wrongField = (userName, password) => postJson("/api/login", {userName, password});
