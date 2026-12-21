import express from 'express';
import admin from './admin.js';
import client from './client.js';
import account from './account.js';

const app = express();
app.use('/client', client);
app.use(account);
app.use('/admin', admin);
