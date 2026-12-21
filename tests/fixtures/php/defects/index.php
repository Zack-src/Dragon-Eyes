<?php

class Users
{
    private function neverCalled()
    {
        return 1;
    }

    public function find($db, $name)
    {
        $db->query("SELECT * FROM users WHERE name = '$name'");
        $db->exec('DELETE FROM users WHERE id = ' . $name);
        system('ping ' . $name);
        eval($name);
        $password = "S3cr3t-Pa55w0rd!";
        try {
            $db->close();
        } catch (Exception $e) {
        }
    }

    public function deep($a, $b, $c, $d, $e, $f, $g)
    {
        if ($a) {
            if ($b) {
                if ($c) {
                    if ($d) {
                        if ($e) {
                            return $f || $g;
                        }
                    }
                }
            }
        }
        return false;
    }
}
