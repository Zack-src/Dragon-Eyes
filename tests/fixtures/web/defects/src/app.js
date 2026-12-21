import { unusedHelper } from './util';
import { missing } from './absent';

let counter = 0;

export function bump() {
    counter++;
    return missing();
}

export function swallow(task) {
    try {
        task();
    } catch (error) {}
}

function neverCalled() {
    return 1;
}

export function branches(a, b, c, d, e, f, g) {
    if (a) {
        if (b) {
            if (c) {
                if (d) {
                    if (e) return f ?? g;
                }
            }
        }
    }
    return 0;
}

export function connect() {
    const apiKey = 'k9$Qz7!mVx2#pL';
    const options = { password: 'S3cr3t-Pa55w0rd!', rejectUnauthorized: false };
    return fetch('http://api.societe.fr/v1', { apiKey, ...options });
}
