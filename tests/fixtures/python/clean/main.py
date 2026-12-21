"""Aucun de ces motifs n'est un défaut."""
import subprocess
import socket  # noqa: F401
from typing import TYPE_CHECKING

from pkg import tools
from pkg.compat import encoding, json
from pkg.tools import TABLE, helper


class Greeter:
    def __init__(self, name):
        self.name = name

    def greet(self):
        return self._format()

    def _format(self):
        return f"Bonjour {self.name}"


@tools.helper
def _registered(value):
    return value


try:
    import chardet
except ImportError:
    chardet = None

if TYPE_CHECKING:
    from pkg.tools import Kind


def describe(kind: "Kind"):
    return json.dumps(encoding())


def main(db, user_id):
    db.execute(f"SELECT * FROM {TABLE} WHERE id = ?", (user_id,))
    db.execute("SELECT id FROM users WHERE id = %s", (user_id,))
    subprocess.run(["ping", user_id])
    subprocess.run("uptime", shell=True)
    try:
        helper(tools.helper(user_id))
    except ValueError:
        # Valeur absente : rien à doubler.
        pass
    return Greeter(user_id).greet()
