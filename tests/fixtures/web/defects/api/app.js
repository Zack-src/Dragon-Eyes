import express from 'express';
import { requireUser } from './guard.js';

export const app = express();

app.post('/login', async (req, res) => res.json(req.body.name));

app.post('/notes', async (req, res) => res.json(1));

app.delete('/account', requireUser, async (req, res) => res.json(1));
