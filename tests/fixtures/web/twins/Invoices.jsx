export function Invoices({rows, add}) {
    return (
        <section className="flex flex-col">
            <header className="flex">
                <h1 className="title">Factures</h1>
                <span className="count">{rows.length}</span>
                <a href="#add" onClick={add}>+</a>
            </header>
            <ul className="list">
                {rows.map((row) => (
                    <li key={row.id} className="row">
                        <strong>{row.name}</strong>
                        <em>{row.date}</em>
                    </li>
                ))}
            </ul>
            <footer>Total</footer>
        </section>
    );
}
