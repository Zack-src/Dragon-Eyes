import os
import subprocess
import json

from .missing import nothing
from app.store import save


def _never_called():
    return nothing


def run(db, name, command, expression, extra):
    db.execute(f"SELECT * FROM users WHERE name = '{name}'")
    db.execute("DELETE FROM users WHERE id = %s" % name)
    os.system("ping " + command)
    subprocess.run(command, shell=True)
    save(eval(expression))
    try:
        save(extra)
    except ValueError:
        pass


def deep(a, b, c, d, e, f, g):
    if a:
        if b:
            if c:
                if d:
                    if e:
                        return f or g
    return None


password = "S3cr3t-Pa55w0rd!"
