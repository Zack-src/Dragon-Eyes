import { run } from "./run.js";

const PERIODS = ["M01", "M02"];

export function register(app, db, challenges) {
    app.post("/period", requireUser, async (req, res) => {
        const month = String(req.body.month);
        const year = String(req.body.year);
        if (!/^M\d{2}$/.test(month) || !PERIODS.includes(year)) {
            res.status(400).end();
            return;
        }
        await db.query(`SELECT id FROM period WHERE label = '${month}' AND year = '${year}'`);
        res.end();
    });

    app.post("/login", loginLimiter, async (req, res) => {
        const mfaToken = validate(req.body).mfa_token;
        const userId = challenges.get(mfaToken);
        await db.load(userId).catch((error) => console.warn("load failed", error));
        console.error(`user ${userId} refused`);
        res.end();
    });

    const run = async (kind) => {
        if (kind > 0) await run(kind - 1);
    };
    run(1).catch(console.error);
}

export function policy(req) {
    return `connect-src http://${req.hostname}:3000 https://${req.hostname}:3000`;
}
