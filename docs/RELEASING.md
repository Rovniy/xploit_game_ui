# Cutting a release

A release is three files: a UPM tarball that installs into Unity, the native
runtime zipped on its own, and the debug symbols of its DLL.

## Why it is half manual

`xploit_game_ui.dll` links against the Unity Native Plugin API headers, which
belong to Unity under the Unity Companion License and are therefore not in this
repository (see [THIRD-PARTY-NOTICES](THIRD-PARTY-NOTICES.md)). A GitHub-hosted
runner has no Unity installed, so it cannot build the DLL.

The workflow splits accordingly:

- **CI verifies the tag.** `.github/workflows/release.yml` builds the whole
  engine and runs all native tests on a hosted runner, checks that the tag
  matches `package.json`, and opens a **draft** release with the notes filled in.
- **You attach the binaries**, built on a machine that has Unity. One command.

If you run the workflow on a self-hosted Windows runner with Unity installed, it
builds and uploads the artifacts itself and there is nothing left to do but
publish.

## Steps

1. **Bump the version** in
   `unity/Packages/com.xploit.game_ui/package.json` and add the section to
   `unity/Packages/com.xploit.game_ui/CHANGELOG.md`. The tag and the version have
   to agree — the workflow fails if they do not. Commit it before the next step: a
   signed tarball names the commit it was packed from.

2. **Build, test and package locally.**

   ```powershell
   .\tools\package.ps1 -Build
   ```

   That configures, builds with link-time code generation (`build.ps1 -Ltcg`), runs
   `ctest`, copies the DLL into the package, and writes:

   ```
   dist\com.xploit.game_ui-<version>.tgz
   dist\xploit_game_ui-native-win-x64.zip
   dist\xploit_game_ui-symbols-win-x64.zip
   ```

   The script stops when something is not committed, when a tag disagrees with the
   version in `package.json`, or when the DLL in the package was built from another
   commit or without `-Ltcg`: `build.ps1` notes in `build/plugin-build.json` what it
   built. `-Trial` packs whatever is there and does not sign it, to try something out.

   It has to say "Signed for the organization …", see [Signing](#signing).

3. **Run the Unity PlayMode tests.** CI cannot, and they are the only coverage of
   the real GPU path.

   ```powershell
   & "<Unity>\Editor\Unity.exe" -batchmode -force-d3d12 -projectPath .\unity\Sandbox `
       -runTests -testPlatform PlayMode -testResults .\build\test-results.xml -logFile .\build\editor.log
   ```

   Close the editor first — it holds the DLL open.

   The EditMode tests enter and leave Play Mode, which the test runner does not
   do in batch mode, so they run in a normal editor that quits when done:

   ```powershell
   & "<Unity>\Editor\Unity.exe" -force-d3d12 -projectPath .\unity\Sandbox `
       -runTests -testPlatform EditMode -testResults .\build\test-editmode.xml -logFile .\build\editor-editmode.log
   ```

4. **Install the tarball into a scratch project** and open the HUD sample. A
   tarball that has never been installed is a tarball that has never been tested.

5. **Tag and push.**

   ```powershell
   git tag v<version>
   git push origin v<version>
   ```

6. **Attach the artifacts and publish** once the workflow's draft release appears:

   ```powershell
   gh release upload v<version> dist\com.xploit.game_ui-<version>.tgz dist\xploit_game_ui-native-win-x64.zip dist\xploit_game_ui-symbols-win-x64.zip
   gh release edit v<version> --draft=false
   ```

## Signing

Unity checks the signature of every tarball since 6.3, and since 6.7 a project
refuses an unsigned one under its default settings. `tools/package.ps1` signs with
Unity's UPM CLI when it knows the organization to sign for. Set it up once:

1. Install the [UPM CLI](https://docs.unity3d.com/Manual/upm-cli-install.html).
2. In the Unity Cloud Dashboard create a service account for the organization, with
   the role **Package Manager Package Signer**, and a key for it.
3. Set these as environment variables of your Windows user. The key stays out of the
   repository, of scripts and of command lines:

   | Variable | Value |
   |---|---|
   | `UPM_ORGANIZATION_ID` | the ID of the organization, or pass `-OrganizationId` |
   | `UPM_SERVICE_ACCOUNT_KEY_ID` | the ID of the key |
   | `UPM_SERVICE_ACCOUNT_KEY_SECRET` | its secret |

The signature is the file `.attestation.p7m` in the tarball. It covers the contents, so
a signed tarball must not be repacked.

## What goes into the tarball

`tools/package.ps1` assembles it and, in doing so, guarantees a few things worth
knowing about:

- The `.pdb` is excluded. It is 100 MB and more of debug symbols and does not
  belong in a package every consumer downloads. It goes into the symbols zip, which is
  kept with the release: no later build gives the symbols of this DLL again, and
  without them the stack of a crash in `xploit_game_ui.dll` is a list of addresses.
- Local editor state (`.idea`, `.vs`, `.vscode`) is stripped, so nothing that git
  ignores leaks into a published artifact.
- `LICENSE.md` and `Third Party Notices.md` are copied in under the names the
  Package Manager displays.
- `Third Party Licences.md` holds the full licence text of everything the binaries
  are made of, which is how the attribution requirements of V8, Skia, ICU, FreeType
  and the rest are met. The list `$madeOf` in the script says what each file consists
  of. The texts come from the vcpkg ports and from `native/third_party/licences`. A
  file in `Plugins/x86_64` that is not in the list, a missing text or a new vcpkg port
  stops the script. The native zip carries the same three licence files.
- The licence files get a `.meta` with a fixed GUID, and a file without a `.meta`
  stops the script: Unity ignores such a file in an installed package and warns.
- `Samples~` keeps its tilde, without which Unity would import it as ordinary
  assets.
