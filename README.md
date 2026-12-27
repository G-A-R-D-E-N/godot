<p align="center">
  <img src="misc/logo/garden_engine_logo.png" width="160" alt="Garden Engine logo">
</p>

<h1 align="center">Garden Engine (G.A.R.D.E.N) - Custom Godot 4.9 Runtime</h1>

<p align="center">
  <strong>Open-source Godot 4.9 engine fork powering Garden Engine's modern open-world RPG runtime.</strong>
</p>

---

## What is G.A.R.D.E.N?

**Garden Engine (G.A.R.D.E.N)** is an open-source, clean-room modern game engine built to run classic large-scale Bethesda RPGs on modern hardware with modern rendering, physics, co-op multiplayer, stability, and zero legacy plugin limits. Players bring their own legally owned game data, and Garden Engine runs it natively on a modern 64-bit runtime.

This repository (`G-A-R-D-E-N/godot`) is our custom **Godot 4.9** engine fork. It provides the core C++ runtime, renderer, physics, audio, and C#/.NET host that powers the Garden Engine game runtime.

### Key Additions Over Upstream Godot 4.9

- **Double-Precision World Coordinates & C#/.NET Runtime:** Built with `precision=double` and `module_mono_enabled=yes` for jitter-free massive open worlds.
- **GardenCore Rendering & Streaming:** Custom OpenPBR material pipeline, authentic multi-layer sky and weather support, HLOD and near-field multi-draw indirect (MDI) batching, path tracing / ReSTIR / DDGI / SSGI, and asynchronous texture streaming.
- **Modern Upscaling & Frame Generation:** GPU-gated integration architecture for DLSS 5 / DLSS 4.5, FSR 4 / FSR 3, and frame generation.
- **Hardened Jolt Physics, Vulkan & D3D12 Backends:** High-entity-count stability, real-time fracture and destruction support, and reduced pipeline stalls.
- **Modern 64-Bit Stability:** Thread-safe scene instantiation, zero legacy plugin limits, and clean modding extensibility.

---

## Game Support Roadmap

<p align="center">
  <img src="misc/logo/garden_engine_roadmap.png" width="100%" alt="Garden Engine Game Support Roadmap: Phase 01 Fallout 4 (Q1 2027 Target) -> Phase 02 Fallout 3 (Full-Scope Upgrade) -> Phase 03 Fallout: New Vegas (Full-Scope Upgrade) -> Phase 04 Beyond">
</p>

1. **Phase 01: Fallout 4 *(Current Focus, Target Release: Q1 2027)***: Core engine, OpenPBR, VanillaSky and Jolt physics, real-time destruction, driveable vehicles, co-op multiplayer, DLSS/FSR, zero plugin limit, full mod and script parity, and full questline completion.
2. **Phase 02: Fallout 3 *(Next, Full-Scope Engine Upgrade)***: Full Capital Wasteland world, OpenPBR and weather pipeline, real-time destruction, driveable vehicles, co-op multiplayer, full quests/AI/combat/DLC/script parity, zero plugin limit, and full mod ecosystem compatibility.
3. **Phase 03: Fallout: New Vegas *(Planned, Full-Scope Engine Upgrade)***: Full Mojave Wasteland world, OpenPBR and weather pipeline, real-time destruction, driveable vehicles, co-op multiplayer, factions, reputation, Hardcore mode, full quest parity, zero plugin limit, and full mod ecosystem compatibility.
4. **Phase 04: Beyond *(Future)***: Expanding Garden Engine's shared modern renderer, physics, and multiplayer core to additional classic open-world RPGs and community-driven worlds.

---

## How to Contribute (Humans & AI-Assisted Workflows)

We welcome clean, purposeful, well-tested pull requests from newcomers and experienced engine devs alike! Start by reading [AGENTS.md](AGENTS.md) and [CONTRIBUTING.md](CONTRIBUTING.md).

### Good Areas to Help Right Now

- **Rendering & Vulkan/D3D12 Performance:** Pipeline cache stalls, RDG barriers, shadow/lighting performance, shader correctness, and `GardenCore/` rendering features.
- **Jolt Physics & Thread Safety:** High-entity-count stability, collision edge cases, and scene instantiation thread safety.
- **Double-Precision (`real_t`) & Cross-Platform Safety:** Fixing `double` vs `float` issues, struct padding/hashing, and Linux / Windows (`MinGW` & `MSVC`) `dev_mode=yes` warnings.
- **Audio, Streaming & Unit Tests:** Memory/lifetime leaks, audio decoding/mixing stability, and focused C++ unit tests under `tests/`.

### Using Claude, GPT/Codex, or Gemini to Contribute

**AI-assisted contributions are welcome here.** What we reject is blind, unreviewed vibe-coding (huge unfocused diffs, dead scaffolding, speculative wrappers, or code you have not read or tested). If you use Claude, GPT/Codex, or Gemini to help write or audit a PR, follow these rules:

1. **Point your agent at `AGENTS.md` first** so it follows our architecture boundaries, build flags, clean-room policy, and CI gates.
2. **Keep every PR small and focused** (one bug, one perf win, or one clean feature per PR).
3. **Review your own diff line by line** before opening the PR, and make sure every line has a clear purpose.
4. **Verify it builds and passes tests** (or clearly state what you verified and what needs CI).

**Copy-paste starter prompt for Claude / GPT / Gemini:**

```text
Read AGENTS.md and CONTRIBUTING.md in this repo first. Run `gh pr list -R G-A-R-D-E-N/godot` to avoid colliding with open PRs. Pick one focused bug fix or performance improvement in [subsystem], fix the root cause cleanly with zero dead code or spaghetti hacks, add a focused unit test, add a timestamped entry to the top of CHANGELOG.md, and verify formatting and clean-room rules before committing.
```

### Quick PR Workflow (Fork -> Branch -> PR)

External contributors cannot push directly to `G-A-R-D-E-N/godot` (pushing directly to `origin` will return HTTP 403). Fork the repository first, push to your fork, and target `G-A-R-D-E-N/godot` branch `main`:

```bash
# Using GitHub CLI (recommended)
gh repo fork G-A-R-D-E-N/godot --remote --remote-name fork
git checkout -b fix/short-descriptive-name origin/main
# ...make your changes, add a timestamped entry to CHANGELOG.md, and commit...
git push -u fork fix/short-descriptive-name
gh pr create -R G-A-R-D-E-N/godot --base main --head <your-github-username>:fix/short-descriptive-name
```

> **Important:**
> - Always target **`G-A-R-D-E-N/godot`** branch **`main`** (if opening via the GitHub web UI, switch the base repository dropdown from `godotengine/godot` to `G-A-R-D-E-N/godot`).
> - Every PR **must** add a timestamped entry to the top of [`CHANGELOG.md`](CHANGELOG.md) (`- [YYYY-MM-DD HH:MM UTC] Clear description of what the PR does.`) or `PR governance` CI will fail.
> - Keep code lean, clean, and purposeful: zero spaghetti code, zero dead/unused scaffolding, and zero clean-room violations.

### Building from Source

Garden Engine builds Godot 4.9 with double precision and C#/.NET support:

```bash
scons platform=windows target=editor precision=double module_mono_enabled=yes
```

See [Godot's official compiling documentation](https://docs.godotengine.org/en/latest/engine_details/development/compiling) for platform prerequisites.

---

## License & Upstream Attribution

This repository is a fork of **[Godot Engine](https://godotengine.org)**, originally developed by Juan Linietsky, Ariel Manzur, and the Godot Engine contributors, and is licensed under the permissive **[MIT License](LICENSE.txt)**.
