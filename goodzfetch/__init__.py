import json
import os
import subprocess

__version__ = "1.4.0"
BINARY = os.path.join(os.path.dirname(os.path.abspath(__file__)), "goodzfetch-bin")


def info():
    """System information as a dict, for use from Python scripts."""
    out = subprocess.run([BINARY, "--json"], capture_output=True, check=True)
    return json.loads(out.stdout.decode(errors="replace"))
