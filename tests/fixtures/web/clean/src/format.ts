function capital(text: string): string {
    return text.charAt(0).toUpperCase() + text.slice(1);
}

export function title(text: string): string {
    try {
        return capital(text);
    } catch {
        // Une valeur absente s'affiche vide.
        return '';
    }
}
