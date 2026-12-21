import {api} from "./server.ts";
import {userOnly} from "./auth.ts";
import {Row, empty} from "./rows.ts";

export interface Route {
    name: string;
}

const PERIODS: Record<string, number[]> = {a: [1]};

const block = (i: number): string => `<td data-col="${i}"></td>`;

export function register(db) {
    api.put("/items/:id", userOnly, async (req, res) => {
        const ids = req.body.ids;
        if (!Array.isArray(ids) || !ids.every((id) => Number.isInteger(id))) {
            res.status(400).end();
            return;
        }
        const values = ids.map((id, index) => `(${id}, ${index + 1})`).join(", ");
        await db.query(`INSERT INTO t (id, rank) VALUES ${values}`);
        res.json(empty());
    });

    api.delete("/items/:id", async (req, res) => {
        res.status(204).end();
    });

    api.post("/login_attempt", async (req, res) => {
        res.status(200).end();
    });

    const rows = Object.entries(PERIODS).map(([name, list]) => {
        return `([name] = '${name}' AND [id] IN (${list.join(", ")}))`;
    });
    db.query(`SELECT id FROM t WHERE ${rows.join(" OR ")}`);
}

export function cell(row: HTMLElement, rank: number) {
    row.insertAdjacentHTML("beforeend", block(rank));
}
