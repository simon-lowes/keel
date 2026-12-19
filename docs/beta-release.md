# Beta release & signing checklist

Every green run of `.github/workflows/build.yml` on `main` builds, validates,
and uploads ready-to-share beta artefacts (retained for 90 days on `main`):

| Artefact | Target | Contents |
|---|---|---|
| `Keel-<version>-build-<N>-macOS.dmg` | macOS 11+ (Apple Silicon & Intel) | Universal `.pkg` installer (AU, VST3, CLAP, Standalone, User guide, Third-party licences) |
| `Keel-<version>-build-<N>-Windows-Setup.exe` | Windows 10/11 (64-bit & 32-bit) | Inno Setup installer (merged 64/32-bit VST3, 64/32-bit CLAP, Standalone, User guide, Third-party licences) |
| `Keel-macOS.tar.gz` | macOS 11+ | Raw universal bundles |
| `Keel-Windows` | Windows 10/11 | Merged 64/32-bit VST3, `CLAP/64-bit`, `CLAP/32-bit`, `Keel.exe`, `Keel (32-bit).exe` |
| `Keel-Linux-x64.tar.gz` | Linux x64 (Ubuntu 22.04 / Debian 12+) | VST3, CLAP, Standalone (`check-glibc.sh` verified) |
| `Keel-Linux-i686.tar.gz` | Linux 32-bit (`i686`, Debian 12+) | VST3, CLAP, Standalone (`check-glibc.sh` verified) |
| `keel-measurement-report` | Reference | Full Markdown measurement report + ViSQOL v3 perceptual scores |

## Automated checks already run on every PR and push

- **macOS (Universal)**: Catch2 engine & plug-in tests, `pluginval` strictness 10, `auval -strict`, `clap-validator`, repeated on the Intel (`x86_64`) slice under Rosetta, `NSMicrophoneUsageDescription` check, `.pkg` install + universal/minos/codesign/reinstall verification, `.dmg` verification.
- **Windows (x64 & x86)**: Catch2 tests, `pluginval` strictness 10 (64-bit release + 32-bit built from source), `clap-validator` (x64), Inno Setup silent install + PE header + static CRT (`dumpbin`) + clean reinstall + clean uninstall verification.
- **Linux (x64 & i686)**: Debian 12 builds, `check-glibc.sh` (Ubuntu 22.04 / Debian 12 compatibility), Catch2 tests, `pluginval` strictness 10 (built from source), `clap-validator` (x64), third-party licence freshness check.
- **Sanitizers & Debug (Linux)**: Clang 20 RealtimeSanitizer (`KEEL_NONBLOCKING` audio path), ThreadSanitizer (concurrent audio/UI/parameter/state stress), AddressSanitizer + UndefinedBehaviorSanitizer, Debug (`JUCE_LOG_ASSERTIONS=1` + pandoc user guide freshness check).
- **Measurement report**: `keel_measure` + ViSQOL v3 audio-mode scoring across every guarantee and scorecard row.

## Signing & notarisation (when credentials are ready)

### macOS (Developer ID + Notarisation)

1. Sign every universal bundle with a **Developer ID Application** certificate, hardened runtime, and secure timestamp before building the `.pkg`:

   ```sh
   for b in dist/Keel.vst3 dist/Keel.component dist/Keel.clap dist/Keel.app; do
       codesign --force --options runtime --timestamp --sign "$APPLE_APP_IDENTITY" "$b"
       codesign --verify --strict --verbose "$b"
   done
   ```

2. Build and sign the `.pkg` with a **Developer ID Installer** certificate:

   ```sh
   APPLE_INSTALLER_IDENTITY="Developer ID Installer: <Name> (<TEAMID>)" \
       bash packaging/macos/build-pkg.sh dist "$VERSION.$BUILD" "$PKG"
   ```

3. Build the `.dmg`, notarise both (or the `.dmg` containing the signed `.pkg`), and staple:

   ```sh
   xcrun notarytool submit "$DMG" --apple-id "$APPLE_ID" --team-id "$TEAM_ID" --password "$APP_PASSWORD" --wait
   xcrun stapler staple "$DMG"
   spctl -a -vv -t open --context context:primary-signature "$DMG"
   ```

### Windows (Authenticode)

Sign `Keel.vst3` (both `x86_64-win` and `x86-win` DLLs), both `Keel.clap` binaries, both standalone `.exe` files, and finally the generated `Keel-*-Windows-Setup.exe` with `signtool sign /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 ...`.

### Pro Tools AAX

See `docs/aax.md` (requires accepting Avid's AAX SDK licence agreement and PACE Eden `wraptool` signing).

## Decisions & listening checks before public launch

Items intentionally left for Simon (see `docs/PLAN.md` and `docs/SCORECARD.md`):

- **Listening pass on styles**: judge the 7 styles on real masters (especially **Rounded**'s sustained-tone harmonic shaping vs Clear/Steady Bass, where ViSQOL scores Rounded higher while steady-sine THD+N flags the clipper). Remember: once v0.1 ships, never retune existing styles — add new opt-in styles instead.
- **Commercial decisions**: pricing ($79–$149 researched), licence/copy-protection scheme (mirror Drenched or separate), surround layouts in v1 vs later.
- **Standards & SDKs**: accept Avid AAX SDK licence if shipping AAX; optionally verify ARIB TR-B32 v1.7 text directly against ITU-R BS.2434-0's figures.
