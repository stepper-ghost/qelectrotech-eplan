# The program updater

QElectroTech can update itself from the GitHub releases of the repository
it was built for. A build without an update source has no updater: no menu
entry, no check, no network access for it.

## Where updates come from

* `QET_UPDATE_REPOSITORY` (CMake, `owner/name`) is fixed at build time and
  compiled in. An edition sets it in `cmake/update_source_default.cmake`.
  A release whose `qet-update.json` names another repository is refused,
  so a build cannot be moved to another code base, such as upstream
  QElectroTech without the edition's extensions.
* The build number is the number of commits of the history built
  (`git rev-list --count HEAD`), or `QET_UPDATE_BUILD` from the
  environment. It grows with every commit of master. A shallow clone or a
  build without git is 0, which is older than every release.
* The newest build is the published release (no draft, no pre-release)
  tagged `build-<N>` with the highest N that has the asset
  `qet-update.json` (`/releases`, the 30 newest). Other releases of the
  repository, such as nightlies, are ignored. The manifest names the
  packages, and its build must match the tag:

```json
{"format": 1, "repository": "owner/name", "build": 12430, "commit": "…",
 "version": "0.200.1", "date": "…", "notes": "…",
 "packages": {
   "linux-x86_64":   {"file": "QElectroTech-build-12430-x86_64.AppImage", "kind": "file",
                      "sha256": "…", "size": 1},
   "windows-x86_64": {"file": "QElectroTech-build-12430-win64.zip", "kind": "zip",
                      "executable": "bin/QElectroTech.exe", "sha256": "…", "size": 1}}}
```

## Releases

`.github/workflows/framework-release.yml` runs on every push to master:

1. Linux: Debug build with all tests (`ctest` under xvfb). If anything
   fails, nothing is published.
2. Linux: Release build, then an AppImage (linuxdeploy). `qet-updater` is
   installed beside the program.
3. Windows: `windows-build.yml` (MSYS2) as a reusable workflow, with the
   build number. Its ready-to-use ZIP holds `bin/qet-updater.exe`.
4. Publish: the release `build-<N>` with both packages, `qet-update.json`
   (`tools/updater/make_update_manifest.py`: size and SHA-256) and the
   commits since the last build as its notes, marked as the latest.

No server of our own is needed.

## In the program

* At start (not when the environment has `QET_NO_UPDATE_CHECK`, as in
  test runs), if the build has an update source and "Check for updates at
  start" is on (the default in such a build), a quiet check runs. Help >
  Check for updates... checks at any time.
* A newer build shows its number, version and changes (the release
  notes). The choices are Install now, Skip this build (not offered again
  at start) and Later. If this computer has no package, or the
  installation cannot be written, the dialog says why and offers the
  release page instead.
* The download shows its progress and can be cancelled. Size and SHA-256
  are checked. A damaged download is deleted and nothing is installed.
* Modified projects: QElectroTech asks to save them, as when it quits. If
  that is cancelled, nothing is installed.
* The helper `qet-updater` (standard C++ and miniz, no Qt) is copied to the
  cache folder and started from there, because it replaces the program
  folder or AppImage it came from. It waits for QElectroTech to end. It
  builds the new version beside the old one (`<target>.new`), moves the
  old one to `<target>.old`, and puts the new one in place. It then starts
  the new version with the projects that were open. If the new version
  ends with an error within 15 s, it puts the old one back and starts it.
  The next start shows what happened (`<cache>/updater/last-result.json`).
* What is replaced: on Windows the program folder (the folder above
  `bin`), on Linux the AppImage file. Projects, settings, element
  collections and add-ons live in the user's folders and are not touched.

## Not supported (yet)

* macOS: no package. The dialog offers the release page.
* Installations the user may not write to (for example `C:\Program Files`
  from the MSI, or a distribution package): the dialog offers the release
  page.
* The packages are checked against the SHA-256 in `qet-update.json`, which
  comes over HTTPS from the same release. There is no signature of our
  own.

## Tests

* `tst_updater`: reading releases (other repository, bad hash, missing
  asset, kind, build), the platform key, installing a folder and a file,
  rollback, bad archives (no program, not a ZIP, names leaving the
  folder), and that the user's data next to the program stays.
* `updater_helper` (Linux, macOS): the helper program itself. It waits
  for the process, replaces an AppImage-like file and a folder from a ZIP,
  restarts with the projects, and rolls back when the new version exits
  with an error.
