# AGENTS.md — Garden Engine Godot Fork (`G-A-R-D-E-N/godot`)

This repository is the custom **Godot 4.9-dev (`precision=double`, C# Mono, Vulkan Forward+, Jolt)** engine fork that powers **Garden Engine** ([G-A-R-D-E-N/Garden-Engine](https://github.com/G-A-R-D-E-N/Garden-Engine)).

All contributors — human developers and AI coding agents alike — must follow the engineering standards, CI checks, and quality bars below.

---

## 1. Core Engineering Philosophy

- **Every line must have a clear purpose.** Do not add speculative helpers, unused flags, dead fallback paths, redundant wrappers, or "just in case" abstractions. Delete obsolete code when replacing it.
- **Keep code lean, clean, and readable.** Prefer small, cohesive functions with shallow nesting and explicit ownership over giant multi-purpose methods.
- **Zero tangled or spaghetti code.**
  - Respect Godot's architecture boundaries (`core/`, `servers/rendering/`, `scene/`, `modules/`, `platform/`, `editor/`).
  - Do not introduce circular includes, cross-layer backdoors, hidden global state, or ad-hoc hacks that bypass `RenderingServer`, `RDG`, `PhysicsServer3D`, or `SceneTree`.
  - Fix root causes cleanly — never stack band-aids on top of broken invariants.
- **Zero regressions to upstream stability or performance.** Rendering, shader, and core hot paths must be allocation-free, thread-safe where required, and guard resource lifetimes cleanly (especially Vulkan/RDG swapchain, buffer, texture, and pipeline teardown).

---

## 2. Fork-Specific Technical Requirements

This fork differs from stock upstream Godot in key ways — keep these in mind on every change:

- **Default branch is `main`** (never `master`; enforced by `.github/workflows/pr-target-main.yml`).
- **Double precision (`precision=double`) + C# Mono (`module_mono_enabled=yes`)** are first-class targets.
  - Watch `real_t` (`double`) vs `float` conversions, struct padding/hashing (zero-initialize padding in hashed structs), and Mono glue/marshaling types.
- **Cross-platform builds:** Every PR must compile cleanly on **Linux x64** and **Windows x64 (MinGW & MSVC)** with `dev_mode=yes` (warnings treated strictly).
- **Custom rendering & engine subsystems:** This fork includes GardenCore rendering features (Full Path Tracing, ReSTIR, DDGI, separate SSIL & SSGI, GTAO, SSR, Volumetric Fog, VisBuf/VGeo, Shadow Cache, and Jolt integration). Keep shader edits bit-exact or explicitly justified, and verify SPIR-V compilation when touching `.glsl` files.

---

## 3. Mandatory Quality & CI Gates

Every PR must pass all checks before merge:

1. **Static & style checks (matches `.github/workflows/garden-ci.yml`):**
   ```bash
   bash ./misc/scripts/gitignore_check.sh
   SKIP=dotnet-format prek run --show-diff-on-failure --from-ref origin/main --to-ref HEAD
   ```
   - Follow Godot C++ formatting (`clang-format`), header include order, and file-hygiene rules.
   - No trailing whitespace, no stray build artifacts, no unrelated formatting churn.
2. **Local build & unit tests:**
   ```bash
   # Linux / Windows editor build (double precision + Mono + tests)
   scons platform=<linuxbsd|windows> target=editor precision=double module_mono_enabled=yes dev_mode=yes module_text_server_fb_enabled=yes debug_symbols=no tests=yes

   # Run C++ unit test suite (or filtered subset during iteration)
   ./bin/godot.* --headless --test --test-case="*<YourArea>*"
   ```
   - Run targeted tests while iterating, and verify the relevant test suite passes before pushing.
3. **Shader verification (whenever touching `*.glsl`):**
   - Compile modified shaders cleanly (via SCons or `glslangValidator`) and check all `#define` / specialization variants you affect.
4. **Mandatory Visual QA (whenever touching rendering, shaders, lighting, fog, camera, physics visuals, or UI):**
   - Unit tests and clean compiles are **not** enough for visual changes.
   - Capture real rendered screenshots (including Baseline / `standard` quality tier where relevant) and **inspect every image critically pixel-by-pixel** for holes, clipping, broken lighting, NaNs/black boxes, shadow/fog artifacts, or layout bugs.
   - Never open or mark a visual PR ready if a rendered screenshot shows an obvious defect.
5. **Automated PR Review & CI:**
   - All required `Garden CI` jobs and `pr-review` checks must be 100% green with **0 open blocking findings** before merge.

---

## 4. Strict Clean-Room & Repo Hygiene Rules

- **Zero proprietary/decompiled references:** Never include third-party decompiled function names, decomp filenames, hex memory addresses (`0x14...`), or byte offsets (`+0x...`) anywhere in source code, shaders, tests, comments, commit messages, or PR descriptions. Describe behavior in plain engine terms.
- **1 task = 1 small, focused PR** branched directly off `main`. Do not mix unrelated refactors, formatting sweeps, or drive-by changes into a bugfix or feature PR.
- **No AI trailers or hook bypasses:** Never add `Co-Authored-By:` or AI attribution trailers to commits, and never use `git commit --no-verify` or `git push --no-verify`.
- **Check active PRs first:** Run `gh pr list` before starting work on hot rendering or core files so your branch does not collide with in-flight changes.

---

## 5. Before Opening a Pull Request

- Rebase cleanly onto the latest `origin/main` (zero merge conflicts).
- Review your full `git diff origin/main...HEAD` line by line:
  - Every change directly serves the PR's stated purpose.
  - No dead code, no tangled cross-layer hacks, no debug leftovers.
  - `gitignore_check.sh` and `prek` pass with zero errors.
  - Build and tests pass (and screenshots are inspected for any visual change).
- Fill out `.github/PULL_REQUEST_TEMPLATE.md` clearly with the root cause, what changed, and how it was verified.
