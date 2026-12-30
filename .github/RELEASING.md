# Releases

The version in `src/cli/args.blood` (`dm_VERSION`) determines the tag and release asset names. Tag `v0.1.0` produces Windows x64 (`setup.exe` and `.zip`) and Linux x64 / arm64 (`.tar.gz`, `.deb`, and `.AppImage`) packages with SHA-256 checksums. The workflow never publishes automatically.

## Prepare

1. For subsequent releases, update the version to the same `X.Y.Z` value in:
   - `src/cli/args.blood` (`dm_VERSION`)
   - `src/cli/args_tests.blood` (`dm_version_text()` assertion)
   - `apps/bmux/commands.blood` (`BMUX_VERSION`)
   - `scripts/install.ps1` (`DisplayVersion`)
2. Add `.github/releases/vX.Y.Z.md` for the exact version. Write short, user-visible highlights as bullets with bold lead-ins. The workflow adds the version, commit count, and distinct author count since the previous stable tag, and appends GitHub-generated notes under a collapsed **Full changelog**.
3. Open a PR. Changes to release notes, packaging scripts, or the release workflow trigger the full check, test, packaging, and extracted-archive smoke-test jobs on Windows and Linux. Download each archive from the workflow run, extract it, and spot-check `bloodterm` and `bmux` on its target platform before signing off.

The changelog compares the latest published stable tag with the tested commit. For the first release it links to the full history through that commit. Using the commit SHA keeps the link valid before the new tag exists.

## Draft and publish

1. Merge the reviewed release changes into `main`. Under **Actions → Release → Run workflow**, select `main`. Leave the `draft` box unchecked for an artifacts-only rehearsal. Check it to prepare an unpublished GitHub Release after all checks pass.
2. Open **Releases** and review the draft. Confirm its target SHA matches the tested workflow run. Check the archives, the SHA-256 files, and the version reported by each extracted executable.
3. Select **Publish release** only after review. Confirm the tag points at the tested commit and download an asset from the public page to verify its checksum.

The draft job refuses to reuse an existing release or tag. If a draft is incomplete, inspect it before discarding it and rerunning. For a published defect, ship a new patch version and leave the original tag intact.

## Local rehearsal

On Windows:

```powershell
blood pkg fetch
blood check
blood test src/
blood test pkg/desktop/
blood test pkg/pipe/
blood test apps/bmux/
blood test pkg/session/
pwsh -NoProfile -ExecutionPolicy Bypass -File scripts\package.ps1
```

On Linux (x86-64 or ARM64):

```bash
blood pkg fetch
blood check
for suite in src/ pkg/desktop/ pkg/pipe/ apps/bmux/ pkg/session/; do
  blood test "$suite"
done
FETCH_WGPU=1 BUILD_DEB=1 BUILD_APPIMAGE=1 FETCH_APPIMAGETOOL=1 bash scripts/package-linux.sh
```

The native archive and `.sha256` checksum appear in `build/`. Only the draft job receives write permission through the built-in GitHub token.
