// La protection de ces routes vient du routeur qui les monte.
import { Router } from 'express';
import users from './users.js';
import { requireAdmin } from './guard.js';

const modules = [users];
const r = Router();
r.use(requireAdmin, ...modules);
export default r;
