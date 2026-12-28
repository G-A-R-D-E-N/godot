<!--
Target `main` (never `master`). Read AGENTS.md and CONTRIBUTING.md before opening this PR.
Keep PRs small, focused, lean, and free of tangled/spaghetti code.
-->

## What problem(s) does this PR solve?

- Describe the root cause and why this change is needed (link issue/ticket if applicable).

## What changed?

- Concise summary of the focused changes made.

## Verification

- [ ] Targets `main` with zero merge conflicts
- [ ] Code is lean, clean, and purposeful (no dead code, no tangled cross-layer hacks, no unrelated churn)
- [ ] Static checks pass (`bash ./misc/scripts/gitignore_check.sh` and `SKIP=dotnet-format prek run --show-diff-on-failure --from-ref origin/main --to-ref HEAD`)
- [ ] Builds cleanly with `precision=double` + `dev_mode=yes` and relevant unit tests pass
- [ ] If rendering, shaders, lighting, camera, or UI were touched: real rendered screenshots were captured and visually inspected with zero visible defects
- [ ] Clean-room check: zero proprietary/decompiled names, hex addresses, or offsets; zero `Co-Authored-By` trailers
