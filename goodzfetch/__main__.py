import os
import sys

from . import BINARY


def main():
    # Replace the Python process so shell/terminal detection sees the real parent.
    os.execv(BINARY, ["goodzfetch", *sys.argv[1:]])


if __name__ == "__main__":
    main()
