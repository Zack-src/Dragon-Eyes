package app;

import java.util.List;

public class Main {
    private int neverCalled() {
        return 1;
    }

    public void find(java.sql.Statement statement, String name) throws Exception {
        statement.executeQuery("SELECT * FROM users WHERE name = '" + name + "'");
        Runtime.getRuntime().exec("ping " + name);
        String password = "S3cr3t-Pa55w0rd!";
        try {
            statement.close();
        } catch (Exception e) {
        }
    }

    public boolean deep(boolean a, boolean b, boolean c, boolean d, boolean e, boolean f, boolean g) {
        if (a) {
            if (b) {
                if (c) {
                    if (d) {
                        if (e) {
                            return f || g;
                        }
                    }
                }
            }
        }
        return false;
    }
}
