# Shipping a build

Everything here runs on your Mac. Friends only ever receive the `.pkg` file.

## Each time you want to send a new build

1. **Bump the version.** Open `CMakeLists.txt` and change the number on this line:

   ```
   project(Cuttlefish VERSION 0.1.0 LANGUAGES C CXX)
   ```

   0.1.0 → 0.1.1 → 0.1.2 and so on. macOS uses this number to decide that a
   package is an upgrade; a second build with the same number may be skipped
   as "already installed", and the friend would keep the old binaries.

2. **Build, sign and notarise.** From the project folder:

   ```bash
   Packaging/build-installer.sh --model ~/.ollama/models/blobs/sha256-3e4cb14174460404e7a233e531675303b2fbf7749c02f91864fe311ab6344e4f --notary-profile stacks
   ```

   This rebuilds the AU, VST3 and app in Release, signs them with the
   Developer ID Application certificate (hardened runtime), bundles the engine
   data, builds the package, signs it with the Developer ID Installer
   certificate, uploads it to Apple's notary service, waits for "Accepted"
   (a few minutes) and staples the ticket. It leaves two files:

   - `dist/Cuttlefish-<version>.pkg` — the **full installer**, about 2.3 GB.
     Plug-ins, app and the engine data. For a first install on a Mac.
   - `dist/Cuttlefish-<version>-update.pkg` — the **update**, a few MB. Plug-ins
     and app only; it reuses the engine data already on the Mac.

   `--update-only` builds just the update (no engine file needed).
   `--skip-build` reuses the binaries already in `build.nosync`.

   If notarizing fails with "No Keychain password item found for profile",
   first check whether the shell can see the keychain at all: run
   `xcrun notarytool history --keychain-profile stacks` from the Terminal (or
   from an unsandboxed shell). notarytool keeps the profile in the data
   protection keychain, which `security find-generic-password` does not
   search and which a sandboxed helper shell cannot reach, so the error can
   appear while the credential is perfectly fine (this happened 2026-10-31).
   Only if that command fails too is the credential really gone (a keychain
   reset, a new Mac): store it again with the `store-credentials` command
   further down, then notarize the packages with `Packaging/notarize.sh`.

   ```bash
   Packaging/notarize.sh dist/Cuttlefish-<version>.pkg dist/Cuttlefish-<version>-update.pkg
   ```

3. **Test the update before sending it.** This installs nothing on your Mac:

   ```bash
   Packaging/test-update.sh dist/Cuttlefish-<version>-update.pkg dist/Stacks-0.1.3-update.pkg
   ```

   It checks the signature and notarisation as Gatekeeper will, every file
   the package installs and where, runs the install scripts on a stand-in
   disk with the older version installed beside other plug-ins, and runs the
   older app and then the new one in a test home with a copy of your library
   under the old names: every file must come through renamed and unchanged,
   and nothing may crash. The second argument is any older package (a copy
   of what the friend has is best). It must end with `UPDATE TEST PASSED`.

4. **Send the right file.** First-timers get the full installer; everyone who
   already has Cuttlefish gets the update. Upload to Drive, Dropbox or similar and
   share the link.

## How updates work (the model in one paragraph)

The 2.3 GB is not the plug-in. It is one data file (the engine, a GGUF) that
the plug-in reads, installed once to `/Library/Application Support/Cuttlefish/models`.
Everything that changes between builds lives in the plug-ins and the app, about
15 MB together. So: a first-timer gets the **full** package once; from then on
every new build goes out as the **update** package, which overwrites the
plug-ins and app in place and leaves the engine data alone. There is always
one copy of Cuttlefish on their Mac, the one most recently sent; nothing piles up,
and their presets and settings (in their home folder) are never touched.

- Someone new later: full package, whatever version is current (the full
  package always carries the current code as well).
- The engine data changes (a different model file): that build must go out as
  the full package again, and this document should say so. The file name the
  plug-in looks for is `Qwen3-4B-Q4_K_M.gguf`; a different model should keep
  that name or `ModelManager::builtInCatalogue` must learn the new one.
- Same version number twice: macOS may treat the second package as already
  installed and skip files. Always bump.

## What the friend does

**Apple silicon only.** The binaries are arm64; the installer refuses Intel
Macs and macOS older than 12. Making Intel work needs a universal build of
the engine (llama.cpp) and would run the engine far too slowly to be useful.

`Packaging/For testers.txt` is the note to send beta testers with the link.


Download, double click, click through. Same steps for the first install and
every update; the new version replaces the old one. The update package only
works on a Mac that has had the full installer once (it has no engine data). Then restart the DAW (or
in Logic: Plug-in Manager → Reset & Rescan). Cuttlefish appears under Hoffman Audio.

Because the package is notarized and stapled, Gatekeeper opens it with a
double click; no right-click → Open, no "Open Anyway".

## What the parts mean

- `--model` is the engine data file (a GGUF) that gets bundled into the
  package and installed to `/Library/Application Support/Cuttlefish/models`. The
  path above is Ollama's copy of Qwen3 4B on this Mac. Any
  `Qwen3-4B-Q4_K_M.gguf` works; the script also looks in
  `~/Library/Application Support/Cuttlefish/models` when `--model` is omitted.
- `--notary-profile stacks` names the Apple credentials stored in the login
  keychain on 2026-10-19 with:

  ```bash
  xcrun notarytool store-credentials stacks --apple-id jhrunner1@gmail.com --team-id P6PE9BPQ2R
  ```

  It asks for an **app-specific password** (made at account.apple.com →
  Sign-In and Security → App-Specific Passwords), not the Apple ID password.
  Only needed again on a new Mac or after the password is revoked.
- Signing uses the "Developer ID Application" and "Developer ID Installer"
  certificates for team P6PE9BPQ2R, already in the login keychain. If they
  expire, renew them at developer.apple.com → Certificates and install the
  new ones; nothing in the script changes.

## Files

- `Packaging/build-installer.sh` — the whole pipeline.
- `Packaging/distribution.xml`, `distribution-update.xml` — the full and update installers' choices and text (no mention of what runs underneath).
- `Packaging/welcome.txt`, `welcome-update.txt`, `conclusion.txt` — the screens the friend reads.
- `Packaging/Cuttlefish.entitlements` — hardened-runtime entitlements for the bundles.
- `dist/` — output, ignored by git.
