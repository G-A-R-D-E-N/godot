<p align="center">
  <img src="misc/logo/garden_engine_logo.png" width="160" alt="Garden Engine logo">
</p>

<h1 align="center">Garden Engine — Custom Godot 4.8 Runtime</h1>

<p align="center">
  <strong>High-performance open-source engine fork powering Garden Engine's modern open-world RPG runtime.</strong>
</p>

---

## What is this repository?

This is the custom **Godot 4.8** engine fork maintained by **G-A-R-D-E-N** for **Garden Engine** — a ground-up modern runtime built to run classic large-scale open-world RPGs with modern rendering, physics, performance, stability, and zero legacy plugin limits.

### Key Engine Additions Over Upstream Godot 4.8

- **Double-Precision World Coordinates & Mono/C# Runtime:** Built with `precision=double` and `module_mono_enabled=yes` for jitter-free massive open worlds.
- **GardenCore Rendering & Streaming:** Custom OpenPBR material pipeline, authentic multi-layer sky & weather support, HLOD & near-field multi-draw indirect (MDI) batching, and asynchronous texture streaming.
- **Modern Upscaling & Frame Generation:** GPU-gated integration architecture for DLSS 5 / DLSS 4.5, FSR 4 / FSR 3, and frame generation.
- **Hardened Jolt Physics, Vulkan & D3D12 Backends:** High-entity-count stability, real-time fracture/destruction support, and reduced pipeline stalls.
- **No Legacy Engine Crashes or Plugin Limits:** Modern 64-bit memory management, thread-safe scene instantiation, and clean modding extensibility.

---

## Game Support Roadmap

<p align="center">
  <img src="misc/logo/garden_engine_roadmap.png" width="100%" alt="Garden Engine Game Support Roadmap: Phase 01 Fallout 4 (Q1 2027 Target) -> Phase 02 Fallout 3 (Full-Scope Upgrade) -> Phase 03 Fallout: New Vegas (Full-Scope Upgrade) -> Phase 04 Beyond">
</p>

1. **Phase 01 — Fallout 4 *(Current Focus • Target Release: Q1 2027)***: Core engine, OpenPBR, VanillaSky & Jolt physics, real-time destruction, driveable vehicles, co-op multiplayer, DLSS/FSR, zero plugin limit, full mod & script parity, and full questline completion.
2. **Phase 02 — Fallout 3 *(Next • Full-Scope Engine Upgrade)***: Full Capital Wasteland world, OpenPBR & weather pipeline, real-time destruction, driveable vehicles, co-op multiplayer, full quests/AI/combat/DLC/script parity, zero plugin limit, and full mod ecosystem compatibility.
3. **Phase 03 — Fallout: New Vegas *(Planned • Full-Scope Engine Upgrade)***: Full Mojave Wasteland world, OpenPBR & weather pipeline, real-time destruction, driveable vehicles, co-op multiplayer, factions, reputation, Hardcore mode, full quest parity, zero plugin limit, and full mod ecosystem compatibility.
4. **Phase 04 — Beyond *(Future)***: Expanding Garden Engine's shared modern renderer, physics, and multiplayer core to additional classic open-world RPGs and community-driven worlds.

---

## Contributing

We welcome clean, purposeful, well-tested pull requests from the community! Please read [CONTRIBUTING.md](CONTRIBUTING.md) and [AGENTS.md](AGENTS.md) before opening a PR.

### Quick PR Workflow (Fork -> Branch -> PR)

External contributors cannot push directly to `G-A-R-D-E-N/godot`. Fork the repository first, push to your fork, and target `G-A-R-D-E-N/godot` branch `main`:

```bash
# Using GitHub CLI (recommended)
gh repo fork G-A-R-D-E-N/godot --remote --remote-name fork
git push -u fork your-branch-name
gh pr create -R G-A-R-D-E-N/godot --base main --head <your-github-username>:your-branch-name
```

> **Important:**
> - Always target **`G-A-R-D-E-N/godot`** branch **`main`** (if opening via the GitHub web UI, switch the base repository dropdown from `godotengine/godot` to `G-A-R-D-E-N/godot`).
> - Every PR **must** add a timestamped entry to the top of [`CHANGELOG.md`](CHANGELOG.md) (`- [YYYY-MM-DD HH:MM UTC] Clear description of what the PR does.`) or `PR governance` CI will fail.
> - Keep code lean, clean, and purposeful — zero spaghetti code, zero dead/unused scaffolding, and zero clean-room violations.

### Building from Source

Garden Engine builds Godot with double precision and C#/.NET support:

```bash
scons platform=windows target=editor precision=double module_mono_enabled=yes
```

See [Godot's official compiling documentation](https://docs.godotengine.org/en/latest/engine_details/development/compiling) for platform prerequisites.

---

## License & Upstream Attribution

This repository is a fork of **[Godot Engine](https://godotengine.org)**, originally developed by Juan Linietsky, Ariel Manzur, and the Godot Engine contributors, and is licensed under the permissive **[MIT License](LICENSE.txt)**.
