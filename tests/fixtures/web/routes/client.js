import { Router } from 'express';
import { rateLimit } from 'express-rate-limit';

const limiter = () => rateLimit({ limit: 5, keyGenerator: (req) => req.body.username });
const guard = limiter();
const r = Router();
r.post('/login', guard, async (req, res) => res.json(1));
r.use(async (req, res, next) => {
    if (!req.get('authorization')) return res.status(401).end();
    next();
});
r.post('/logout-all', async (req, res) => res.json(1));
r.post('/ping', async (req, res) => res.json(1));
export default r;
