# Contributing to Garden Engine's Godot 4.9 Fork (`G-A-R-D-E-N/godot`)

Thanks for helping build the custom **Godot 4.9** (`precision=double`, C# Mono, Vulkan Forward+, Jolt) engine fork powering **Garden Engine**!

Before opening a pull request, please read **[AGENTS.md](AGENTS.md)**. It is the single source of truth for our engineering standards, CI checks, build flags, and quality gates.

---

## Quick Start (External Contributors)

1. **Fork the repo and create a branch off `main`** (never `master`; pushing directly to `G-A-R-D-E-N/godot` will return HTTP 403):
   ```bash
   gh repo fork G-A-R-D-E-N/godot --remote --remote-name fork
   git fetch origin main
   git checkout -b fix/short-descriptive-name origin/main
   ```
2. **Check active PRs** (`gh pr list -R G-A-R-D-E-N/godot`) before editing hot files in `servers/rendering/`, `GardenCore/`, `core/`, or `scene/` to avoid merge conflicts.
3. **Add a timestamped `CHANGELOG.md` entry** under `## Garden Engine Fork Entries`:
   ```markdown
   - [YYYY-MM-DD HH:MM UTC] Clear description of what the PR does.
   ```
4. **Build & test locally** (matches `.github/workflows/garden-ci.yml`):
   ```bash
   scons platform=<linuxbsd|windows> target=editor precision=double module_mono_enabled=yes dev_mode=yes module_text_server_fb_enabled=yes debug_symbols=no tests=yes
   ./bin/godot.* --headless --test
   ```
5. **Run static & formatting checks** before pushing:
   ```bash
   bash ./misc/scripts/gitignore_check.sh
   SKIP=dotnet-format prek run --show-diff-on-failure --from-ref origin/main --to-ref HEAD
   ```
6. **Push to your fork and open a PR targeting `G-A-R-D-E-N/godot` `main`:**
   ```bash
   git push -u fork fix/short-descriptive-name
   gh pr create -R G-A-R-D-E-N/godot --base main --head <your-github-username>:fix/short-descriptive-name
   ```

---

## Using AI Coding Assistants (Claude, GPT/Codex, Gemini)

AI-assisted PRs are welcome! To make sure your PR gets merged smoothly:

- Point your agent at **[AGENTS.md](AGENTS.md)** before it writes any code.
- Keep the scope tight (one clear fix or improvement per PR) instead of shipping giant unreviewed dumps.
- Review every line of your diff yourself, remove any dead code or speculative wrappers, and verify builds/tests.

---

## Non-Negotiable Contribution Standards

- **Lean, clean, purposeful code:** Every line must solve a real problem. No dead code, no speculative wrappers, no bloat.
- **Zero tangled / spaghetti code:** Respect subsystem boundaries and fix root causes rather than layering hacks.
- **Double-precision & cross-platform safe:** Verify `real_t` (`double`) types, struct padding/hashing, and Linux + Windows (`MinGW` & `MSVC`) compatibility under `dev_mode=yes`.
- **Visual QA for visual changes:** If your PR touches rendering, shaders, lighting, fog, camera, or UI, capture and critically inspect real rendered screenshots before marking the PR ready.
- **Strict clean-room policy:** Never include proprietary/decompiled symbol names, decomp filenames, hex addresses, or byte offsets in code, comments, commits, or PR descriptions.
- **Focused PRs & clean commits:** One logical change per PR, targeting `main`, with a timestamped `CHANGELOG.md` entry. Do not add `Co-Authored-By` / AI attribution trailers and never bypass hooks with `--no-verify`.

For broader Garden Engine architecture and gameplay repo onboarding, see [G-A-R-D-E-N/Garden-Engine](https://github.com/G-A-R-D-E-N/Garden-Engine).
