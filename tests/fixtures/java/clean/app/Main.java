package app;

import app.util.Names;

public class Main {
    public static void main(String[] args) throws Exception {
        new Main().run(null, args.length);
    }

    private void run(java.sql.PreparedStatement statement, int count) throws Exception {
        statement.setInt(1, count);
        statement.executeQuery();
        if (count > 2) {
            log(Names.of(count));
        } else if (count > 1) {
            log("deux");
        }
        try {
            statement.close();
        } catch (Exception e) {
            // Déjà fermé : rien à faire.
        }
    }

    @Deprecated
    private void legacy() {}

    private void log(String text) {
        System.out.println(text);
    }
}
