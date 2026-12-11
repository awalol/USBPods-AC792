# Repository instructions

## Project scope

- The AC7925BE application lives in `sdk/apps/USBPods`. Its board target is under `sdk/apps/USBPods/board/wl83`.
- Shared SDK changes under `sdk/apps/common/` and `sdk/cpu/wl83/` must stay behind the existing `USBPODS_WEB_CONFIG` or equivalent application guard when they are specific to USBPods.
- Treat `upstream/` as a reference copy. Do not modify it while changing the AC7925BE port.
- Preserve the original SDK behavior for applications other than USBPods.

## Build and verification

- The normal Windows build uses `sdk/tools/utils/make.exe -C sdk`.
- Select UAC with `UAC=1` or `UAC=2`. Select the optional LHDC Source path with `LHDC=1` or `LHDC=0`.
- The firmware and map outputs are shared under `sdk/cpu/wl83/tools/`. Record the target and build mode when reporting a result.
- Use the relevant scripts under `sdk/apps/USBPods/tools/` for host verification. Keep board logs and temporary audit artifacts under `tmp/`.
- Do not describe a host simulation or a successful link as an on-board result. Record hardware, firmware mode, logs, and the exact verified behavior in `references/`.

## Documentation

- Keep `README.md` files focused on project overviews, prerequisites, build commands, and usage instructions.
- Put investigation conclusions in `references/`. This includes bug causes and fixes, SDK or protocol audits, compatibility findings, build and board verification results, performance measurements, and unresolved validation.
- Write one reference document per topic. Use `YYYY-MM-DD-<project>-<topic>.md` for dated investigations and add each document to `references/README.md`.
- Include the affected hardware and software versions, evidence sources, reproduction commands or log paths, and a clear distinction between verified results and assumptions.
- Treat dated reports as historical records. When later work changes a conclusion, write a follow-up report and link both reports from the index.
- A README may link to a reference report, but should not copy its investigation narrative or conclusions.
- Preserve existing SDK and third-party documentation when changing project documentation. Do not rewrite unrelated README files.

## Commit conventions

- Keep feature core implementation, tooling, and tests in separate commits; do not mix these change types in one commit.
- Commit the feature core implementation first. Commit related tooling changes afterward in their own commit, then commit tests in a separate commit.
- If a change includes only one of these categories, commit only that category. Keep documentation or other unrelated changes separate as well.
- Use a clear commit subject with a conventional type and concise scope, for example `feat(usbpods): add ...`, `chore(tools): update ...`, or `test(usbpods): cover ...`.
