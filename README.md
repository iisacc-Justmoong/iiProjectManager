# iiProjectManager

A standalone C++23 SDK for goal-centered, self-describing `.iiproject` packages. It defines project identities, user-specified goals, typed semantic graphs, resources, provenance, validation, and a disposable SQLite search index. Applications supply the storage port; the SDK does not depend on another iiSDK module or Qt.

The separately built [iiFileProvider integration](example/FileProvider/README.md) implements the package port using iiFileProvider, including exclusive creation, atomic metadata publication, and bounded asset import. See [the design and package contract](docs/Design.md) for the format and its operational limits.

```sh
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

`IIPROJECTMANAGER_WITH_SQLITE=OFF` omits the optional index. `install.sh` installs to `~/.local/SDK/iiProjectManager` by default. The installed CMake targets are `iiProjectManager::iiProjectManager` and, when enabled, `iiProjectManager::Sqlite`.

The module and tests build in `build/`; the compatibility links and isolated
test resources are described in [BuildLayout.md](docs/BuildLayout.md).

<!-- workspace-docs:readme:start -->
## Documentation entry points

- Human overview: this English `README.md`.
- Agent instructions: [AGENT.md](AGENT.md).
- Human documentation: [documentation index](docs/README.md).
- Structured agent documentation: [agent index](docs/agent-index.json).

### Child projects

- [`SDK/iiProjectManager/example/FileProvider`](example/FileProvider/README.md)
<!-- workspace-docs:readme:end -->
