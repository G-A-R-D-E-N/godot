# Contributing to Garden Engine's Godot Fork (`G-A-R-D-E-N/godot`)

Thanks for helping build the custom Godot 4.9-dev (`precision=double`, C# Mono, Vulkan Forward+, Jolt) engine fork powering **Garden Engine**!

Before opening a pull request, please read **[AGENTS.md](AGENTS.md)** — it is the single source of truth for our engineering standards, CI checks, build flags, and quality gates.

---

## Quick Start

1. **Branch off `main`** (never `master`):
   ```bash
   git fetch origin main
   git checkout -b fix/short-descriptive-name origin/main
   ```
2. **Check active PRs** (`gh pr list`) before editing hot files in `servers/rendering/`, `core/`, or `scene/` to avoid merge conflicts.
3. **Build & test locally** (matches `.github/workflows/garden-ci.yml`):
   ```bash
   scons platform=<linuxbsd|windows> target=editor precision=double module_mono_enabled=yes dev_mode=yes module_text_server_fb_enabled=yes debug_symbols=no tests=yes
   ./bin/godot.* --headless --test
   ```
4. **Run static & formatting checks** before pushing:
   ```bash
   bash ./misc/scripts/gitignore_check.sh
   SKIP=dotnet-format prek run --show-diff-on-failure --from-ref origin/main --to-ref HEAD
   ```

---

## Non-Negotiable Contribution Standards

- **Lean, clean, purposeful code:** Every line must solve a real problem. No dead code, no speculative wrappers, no bloat.
- **Zero tangled / spaghetti code:** Respect subsystem boundaries and fix root causes rather than layering hacks.
- **Double-precision & cross-platform safe:** Verify `real_t` (`double`) types, struct padding/hashing, and Linux + Windows (`MinGW` & `MSVC`) compatibility under `dev_mode=yes`.
- **Visual QA for visual changes:** If your PR touches rendering, shaders, lighting, fog, camera, or UI, capture and critically inspect real rendered screenshots before marking the PR ready.
- **Strict clean-room policy:** Never include proprietary/decompiled symbol names, decomp filenames, hex addresses, or byte offsets in code, comments, commits, or PR descriptions.
- **Focused PRs & clean commits:** One logical change per PR, targeting `main`. Do not add `Co-Authored-By` / AI attribution trailers and never bypass hooks with `--no-verify`.

For broader Garden Engine architecture and gameplay repo onboarding, see [G-A-R-D-E-N/Garden-Engine](https://github.com/G-A-R-D-E-N/Garden-Engine).
