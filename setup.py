import os
import shlex
import shutil
import subprocess
import sys

from setuptools import Distribution, setup
from setuptools.command.build_py import build_py


class Build(build_py):
    def run(self):
        super().run()
        if not sys.platform.startswith("linux"):
            raise SystemExit("goodzfetch only supports Linux")
        out = os.path.join(self.build_lib, "goodzfetch", "goodzfetch-bin")
        cc = shlex.split(os.environ.get("CC", "cc"))
        subprocess.check_call([*cc, "-O2", "-std=c11", "src/goodzfetch.c", "-o", out])
        if os.path.exists("logos.db"):
            shutil.copy("logos.db", os.path.dirname(out))


class Binary(Distribution):
    def has_ext_modules(self):
        return True


setup(
    name="goodzfetch",
    version="1.5.0",
    description="A fast, riceable system fetch for Linux",
    packages=["goodzfetch"],
    cmdclass={"build_py": Build},
    distclass=Binary,
    entry_points={"console_scripts": ["goodzfetch=goodzfetch.__main__:main"]},
    python_requires=">=3.8",
)
