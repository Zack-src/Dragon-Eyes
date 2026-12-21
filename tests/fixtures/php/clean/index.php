<?php

class Users
{
    public function find($db, $id)
    {
        $query = $db->prepare('SELECT * FROM users WHERE id = ?');
        $query->execute([$id]);
        if ($id > 2) {
            return $this->format($id);
        } elseif ($id > 1) {
            return null;
        }
        return array_map([$this, 'clean'], [$id]);
    }

    private function format($id)
    {
        return "Utilisateur $id";
    }

    private function clean($value)
    {
        return trim($value);
    }
}
