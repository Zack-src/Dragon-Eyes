import json
import sys

if sys.platform == "win32":

    def encoding():
        return "mbcs"

else:

    def encoding():
        return "utf-8"
