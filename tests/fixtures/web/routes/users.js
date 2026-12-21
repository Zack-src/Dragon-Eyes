import { Router } from 'express';
import { z } from 'zod';

const schema = z.object({ name: z.string() });
const r = Router();
r.post('/users', async (req, res) => res.json(schema.parse(req.body)));
r.delete('/users/:id', async (req, res) => res.json(1));
r.post('/users/:id/password-reset', async (req, res) => res.json(1));
r.put('/users/:id', async (req, res) => res.json(z.object({ a: z.string() }).parse(req.body)));
export default r;
