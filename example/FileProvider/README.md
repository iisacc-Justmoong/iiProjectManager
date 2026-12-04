# iiFileProvider package integration

This independently configured application-owned bridge connects `iiProjectManager` to iiFileProvider's native file APIs. It creates and reads `.iiproject` directories, publishes metadata through the provider, imports assets in bounded chunks, and can open the rebuildable SQLite index. It does not add an SDK-to-SDK dependency to iiProjectManager.

See [the integration contract](docs/Integration.md) for ownership, concurrency, platform, and portability details.

The optional `ii-project` executable exposes JSON inspection, queries, resource resolution, user edits, and separately recorded agent proposals. The executable's claimed actor is not authentication; a host must authorize access before exposing it to an untrusted caller.

<!-- workspace-docs:readme:start -->
## Documentation entry points

- Human overview: this English `README.md`.
- Agent instructions: [AGENT.md](AGENT.md).
- Human documentation: [documentation index](docs/README.md).
- Structured agent documentation: [agent index](docs/agent-index.json).
<!-- workspace-docs:readme:end -->
