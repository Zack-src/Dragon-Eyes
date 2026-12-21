export function Create({value}) {
    return (
        <main>
            <input value={value} />
            <footer className="actions">
                <button className="back"><span>Retour</span></button>
                <button className="next"><span>Suite</span><em>→</em></button>
            </footer>
        </main>
    );
}
