export function Edit({rows}) {
    return (
        <article>
            <table><tbody>{rows}</tbody></table>
            <footer className="actions">
                <button className="back"><span>Retour</span></button>
                <button className="next"><span>Suite</span><em>→</em></button>
            </footer>
        </article>
    );
}
