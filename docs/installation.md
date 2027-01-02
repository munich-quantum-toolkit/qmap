<!--- This file has been generated from an external template. Please do not modify it directly. -->
<!--- Changes should be contributed to https://github.com/munich-quantum-toolkit/templates. -->

# Installation

MQT QMAP is primarily developed as a C++20 library with Python bindings. The
Python package is available on [PyPI](https://pypi.org/project/mqt.qmap/) and
can be installed on all major operating systems with all
[officially supported Python versions](https://devguide.python.org/versions/).

(uv-recommendation)=
:::::{tip}

We recommend [uv][uv], a Python package and project manager from
[Astral](https://astral.sh/), the creators of [Ruff][ruff]. You can use uv to
install Python, manage virtual environments and install packages.

If you do not have uv, run the installer for your platform:

::::{tab-set}
:sync-group: platform

:::{tab-item} Linux and macOS
:sync: unix

```sh
curl -LsSf https://astral.sh/uv/install.sh | sh
```

:::

:::{tab-item} Windows (PowerShell)
:sync: windows

```powershell
powershell -ExecutionPolicy ByPass -c "irm https://astral.sh/uv/install.ps1 | iex"
```

:::

::::

See the [uv documentation][uv] for more information.

:::::

(virtual-environment)=

## Set Up a Virtual Environment

If you already have an active virtual environment, skip to
{ref}`install-package`. Otherwise, create and activate a virtual environment in
your project directory:

::::::{tab-set}
:sync-group: installer

:::::{tab-item} uv _(recommended)_
:sync: uv

::::{tab-set}
:sync-group: platform

:::{tab-item} Linux and macOS
:sync: unix

```bash
uv venv
source .venv/bin/activate
```

:::

:::{tab-item} Windows (PowerShell)
:sync: windows

```powershell
uv venv
.\.venv\Scripts\Activate.ps1
```

:::

::::

:::::

:::::{tab-item} {code}`pip`
:sync: pip

::::{tab-set}
:sync-group: platform

:::{tab-item} Linux and macOS
:sync: unix

```bash
python3 -m venv .venv
source .venv/bin/activate
```

:::

:::{tab-item} Windows (PowerShell)
:sync: windows

```powershell
py -m venv .venv
.\.venv\Scripts\Activate.ps1
```

:::

::::

:::::

::::::

In each new terminal, run only the second command to reactivate the environment.

(install-package)=

## Install MQT QMAP

Run the install command in the active environment:

::::{tab-set}
:sync-group: installer

:::{tab-item} uv _(recommended)_
:sync: uv

```sh
uv pip install mqt.qmap
```

:::

:::{tab-item} {code}`pip`
:sync: pip

```sh
python -m pip install mqt.qmap
```

:::

::::

In most cases, no compilation is required; a platform-specific prebuilt wheel is
downloaded and installed.

Verify the installation by printing the installed version:

```sh
python -c "from importlib.metadata import version; print(version('mqt.qmap'))"
```

## Building from Source for Performance

To get the best performance and enable platform-specific optimizations not
available in portable wheels, we recommend building the library from source:

::::{tab-set}
:sync-group: installer

:::{tab-item} uv _(recommended)_
:sync: uv

```sh
uv pip install mqt.qmap --no-binary mqt.qmap
```

:::

:::{tab-item} {code}`pip`
:sync: pip

```sh
python -m pip install mqt.qmap --no-binary mqt.qmap
```

:::

::::

This requires a C++20-capable
[C++ compiler](https://en.wikipedia.org/wiki/List_of_compilers#C++_compilers)
and [CMake](https://cmake.org/) 3.28 or newer.

## Integrating MQT QMAP into Your Project

To use the MQT QMAP Python package in your project, add it as a dependency in
your {code}`pyproject.toml` or {code}`setup.py`. This ensures the package is
installed when your project is installed.

::::{tab-set}

:::{tab-item} uv _(recommended)_

```sh
uv add mqt.qmap
```

:::

:::{tab-item} {code}`pyproject.toml`

```toml
[project]
# ...
dependencies = ["mqt.qmap>=<version>"]
# ...
```

:::

:::{tab-item} {code}`setup.py`

```python
from setuptools import setup

setup(
    # ...
    install_requires=["mqt.qmap>=<version>"],
    # ...
)
```

:::

::::

If you want to integrate the C++ library directly into your project, you can
either

- add it as a [Git submodule][git-submodule] and build it as part of your
  project, or
- install MQT QMAP on your system and use CMake's {code}`find_package()` command
  to locate it, or
- use CMake's [{code}`FetchContent`][FetchContent] module to combine both
  approaches.

::::{tab-set}

:::{tab-item} {code}`FetchContent`

This is the recommended approach because it lets you detect installed versions
of MQT QMAP and only downloads the library if it is not available on the system.
Furthermore, CMake's [{code}`FetchContent`][FetchContent] module provides
flexibility in how the library is integrated into the project.

```cmake
include(FetchContent)
set(FETCH_PACKAGES "")

# cmake-format: off
set(MQT_QMAP_MINIMUM_VERSION "<minimum_version>"
    CACHE STRING "MQT QMAP minimum version")
set(MQT_QMAP_VERSION "<version>"
    CACHE STRING "MQT QMAP version")
set(MQT_QMAP_REV "<revision>"
    CACHE STRING "MQT QMAP identifier (tag, branch or commit hash)")
set(MQT_QMAP_REPO_OWNER "munich-quantum-toolkit"
    CACHE STRING "MQT QMAP repository owner (change when using a fork)")
# cmake-format: on
FetchContent_Declare(
  mqt-qmap
  GIT_REPOSITORY https://github.com/${MQT_QMAP_REPO_OWNER}/qmap.git
  GIT_TAG ${MQT_QMAP_REV}
  FIND_PACKAGE_ARGS ${MQT_QMAP_MINIMUM_VERSION})
list(APPEND FETCH_PACKAGES mqt-qmap)

# Make all declared dependencies available.
FetchContent_MakeAvailable(${FETCH_PACKAGES})
```

:::

:::{tab-item} Git submodule

Adding the library as a [Git submodule][git-submodule] is a simple approach.
However, Git submodules can be cumbersome, especially when working with multiple
branches or versions of the library. First, add the submodule to your project
(e.g., in the {code}`external` directory):

```sh
git submodule add https://github.com/munich-quantum-toolkit/qmap.git external/mqt-qmap
```

Then add the following line to your {code}`CMakeLists.txt` to make the library's
targets available in your project:

```cmake
add_subdirectory(external/mqt-qmap)
```

:::

:::{tab-item} {code}`find_package()`

You can install MQT QMAP on your system after building it from source:

```sh
git clone https://github.com/munich-quantum-toolkit/qmap.git mqt-qmap
cd mqt-qmap
cmake -S . -B build
cmake --build build
cmake --install build
```

Then, in your project's {code}`CMakeLists.txt`, use {code}`find_package()` to
locate the installed library:

```cmake
find_package(mqt-qmap <version> REQUIRED)
```

:::

::::

(development-setup)=

## Development Setup

Set up a reproducible development environment for MQT QMAP. This is the
recommended starting point for both bug fixes and new features. For detailed
guidelines and workflows, see {doc}`contributing`.

1. Get the code:

   ::::{tab-set}

   :::{tab-item} External Contribution

   If you do not have write access to the
   [munich-quantum-toolkit/qmap](https://github.com/munich-quantum-toolkit/qmap)
   repository, fork the repository on GitHub (see
   <https://docs.github.com/en/get-started/quickstart/fork-a-repo>) and clone
   your fork locally:

   ```sh
   git clone git@github.com:your_name_here/qmap.git mqt-qmap
   ```

   :::

   :::{tab-item} Internal Contribution

   If you have write access to the
   [munich-quantum-toolkit/qmap](https://github.com/munich-quantum-toolkit/qmap)
   repository, clone the repository locally:

   ```sh
   git clone git@github.com:munich-quantum-toolkit/qmap.git mqt-qmap
   ```

   :::

   ::::

2. Change into the project directory:

   ```sh
   cd mqt-qmap
   ```

3. Create a branch for local development:

   ```sh
   git checkout -b name-of-your-bugfix-or-feature
   ```

   Now you can make your changes locally.

4. Install the project and its development dependencies:

   ::::{tab-set}
   :sync-group: installer

   :::{tab-item} uv _(recommended)_
   :sync: uv

   If you need to install uv, follow the
   {ref}`instructions above <uv-recommendation>`. Then run:

   ```sh
   uv sync
   ```

   :::

   :::{tab-item} {code}`pip`
   :sync: pip

   {ref}`Create and activate a virtual environment <virtual-environment>` in the
   project directory using the {code}`pip` instructions. Then install the
   project and its development dependencies:

   ```sh
   python -m pip install -U pip
   python -m pip install -e . --group dev
   ```

   :::

   ::::

5. Install pre-commit hooks to ensure code quality:

   To run the linters and formatters manually, use [Nox][nox]:

   ```sh
   uvx nox -s lint
   ```

   We recommend running these checks on every commit. Install [prek][prek] using
   one of the following methods:

   ::::{tab-set}

   :::{tab-item} Linux and macOS

   ```sh
   curl --proto '=https' --tlsv1.2 -LsSf https://github.com/j178/prek/releases/latest/download/prek-installer.sh | sh
   ```

   :::

   :::{tab-item} Windows (PowerShell)

   ```powershell
   powershell -ExecutionPolicy ByPass -c "irm https://github.com/j178/prek/releases/latest/download/prek-installer.ps1 | iex"
   ```

   :::

   :::{tab-item} uv

   ```sh
   uv tool install prek
   ```

   :::

   ::::

   Then run:

   ```sh
   prek install
   ```

<!-- Links -->

[FetchContent]: <https://cmake.org/cmake/help/latest/module/FetchContent.html>
[git-submodule]: <https://git-scm.com/docs/git-submodule>
[nox]: <https://nox.thea.codes/en/stable/>
[prek]: <https://prek.j178.dev>
[uv]: <https://docs.astral.sh/uv/>
[ruff]: <https://docs.astral.sh/ruff/>
