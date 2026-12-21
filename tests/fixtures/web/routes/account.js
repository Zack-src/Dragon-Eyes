import { Router } from 'express';
import { requireUser } from './guard.js';

const r = Router();
r.use(['/me/configs'], requireUser);
r.post('/me/configs/:id', async (req, res) => res.json(1));
r.put('/me/name', async (req, res) => {
    if (!req.user) return res.status(401).end();
    res.json(1);
});
r.get('/public', async (req, res) => res.json(new Map().get('a')));
export default r;
