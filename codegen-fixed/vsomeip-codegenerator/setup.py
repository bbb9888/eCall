from setuptools import setup, find_packages
import re
from pathlib import Path

# get version   from someip_gen/__init__.py
init_file = Path(__file__).parent / "someip_gen" / "__init__.py"
version_match = re.search(r'__version__\s*=\s*["\']([^"\']*)["\']', init_file.read_text())
version = version_match.group(1) if version_match else "0.0.0"

setup(
    name="someip-gen",
    version=version,
    description="SOME/IP client/server code generator from FIDL + proto",
    python_requires=">=3.9",
    packages=find_packages(),
    package_data={
        "someip_gen": [
            "templates/**/*.j2",
            "generic/*.fidl",
            "generic/*.proto",
        ],
    },
    install_requires=[
        "click>=8.0",
        "jinja2>=3.0",
    ],
    entry_points={
        "console_scripts": [
            "someip-gen=someip_gen.cli:main",
        ],
    },
)