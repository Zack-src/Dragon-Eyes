import express from "express";
import {app} from "./app.js";

const router = express.Router();

router.get("/", (req, res) => res.json([]));
router.patch("/:id/name", (req, res) => {
    const {username} = req.body;
    res.json({username});
});

app.use("/api/users", router);

app.post("/api/login", (req, res) => {
    res.json({ok: req.body.username === req.body.password});
});

// Chemins rangés dans une liste : la route ne les écrit pas.
const readers = ["/api/reports/daily", "/api/reports/weekly"];
for (const path of readers) {
    app.post(path, (req, res) => res.json([]));
}
