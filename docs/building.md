# Build, update and package CrateSnip

[CrateSnip](../README.md) / Build guide

The editor is a standalone Windows app built with [JUCE](https://juce.com/). The foobar2000 launcher is a separate x64 DLL. When you choose **Cut samples…**, the DLL starts the `CrateSnip.exe` **beside it**. A `.fb2k-component` package contains a copy of both files.

## Choose what to update

| Goal | What to run | What changes |
| --- | --- | --- |
| Try the editor without changing a foobar2000 install | [Build the Release app](#build-the-release-app) | The executable in this checkout’s `build` folder |
| Update an existing standard installation after editing the app | [Run `build.cmd`](#refresh-an-installed-editor) | Debug and Release builds, plus the installed EXE if found |
| Install for the first time, update a portable copy, change the launcher, or share a build | [Build the component package](#build-the-component-package), then [install it](../README.md#install-in-foobar2000) | The package captures the Release EXE and launcher DLL. Installation updates foobar2000. |
| Run the automated checks | [Build and run the tests](testing.md#build-and-run-the-tests) | A separate test executable |

**A successful `build.cmd` run can leave an old installer on disk.** Reinstalling that installer restores its bundled EXE. Recreate the package whenever you want it to include a new editor build.

## Prepare the checkout

Use PowerShell on Windows with Git, Visual Studio 2022 or later with **Desktop development with C++** and a Windows SDK, and CMake 3.22 or later with support for your Visual Studio version. On 64-bit Intel or AMD Windows, these commands build for x64 by default. The foobar2000 SDK is only needed to build the launcher.

For a new checkout, clone the repository with its pinned JUCE submodule.

```powershell
git clone --recurse-submodules https://github.com/christj6/crate-snip.git
Set-Location .\crate-snip
```

If you already have the repository, open PowerShell at its root, the folder containing `build.cmd`. Check the location and commit, especially if you have more than one clone.

```powershell
git rev-parse --show-toplevel
git status --short --branch
git log -1 --oneline
git submodule update --init --recursive
```

Build and package from the **same checkout**. Each clone has its own sources, CMake cache, Release app and package. Building one clone can update the shared installed EXE while leaving the other clone’s files untouched.

## Build the Release app

From the repository root, run each command after the previous one succeeds.

```powershell
cmake -S . -B build
cmake --build build --config Release --target CrateSnip --parallel
```

The result is `build\CrateSnip_artefacts\Release\CrateSnip.exe`. If you want an installer, [package this build](#build-the-component-package). To try it without foobar2000, replace the example path with a supported local file. Use an absolute path.

```powershell
.\build\CrateSnip_artefacts\Release\CrateSnip.exe 'C:\Music\example.wav' --position 12.5
```

`--position` takes seconds. `--artist` and `--title` supply optional tags for filename suggestions. Pause and Resume need a connection to the player, so use the native **Cut samples…** command to test those controls.

## Refresh an installed editor

Close all CrateSnip windows first. You can leave foobar2000 running for an editor-only update.

```powershell
.\build.cmd
```

The [build script](../build.cmd) configures `build\` on first use and builds Debug followed by Release. It also builds the test target if enabled, but it does not run the tests.

If the following file already exists, the script replaces it with the new Release EXE.

```text
%APPDATA%\foobar2000-v2\user-components-x64\foo_cratesnip\CrateSnip.exe
```

Look for **Updated foobar2000's copy of CrateSnip.exe** in the output. The next **Cut samples…** uses that copy. If the file is absent, the script skips the copy. For a portable installation or another profile location, install a fresh package in that player.

## Build the component package

1. [Build the Release app](#build-the-release-app) from the desired commit. The packaging script checks that the EXE exists and uses it as is.
2. Download and extract the [foobar2000 SDK](https://www.foobar2000.org/SDK). Use the folder that contains both `pfc\` and `foobar2000\`. For example, if the header is `C:\SDKs\fb2k\foobar2000\SDK\foobar2000.h`, the SDK root is `C:\SDKs\fb2k`.
3. From the repository root, set the SDK path and check for the header. If the check returns `False`, correct the path before running the [launcher build](../launcher/build.ps1).

```powershell
$sdk = 'C:\SDKs\fb2k'
Test-Path (Join-Path $sdk 'foobar2000\SDK\foobar2000.h')
```

Once the check returns `True`, build the package.

```powershell
.\launcher\build.ps1 -SdkDirectory $sdk
```

The script finds MSBuild, builds `foo_cratesnip.dll` for x64 and packs it with `CrateSnip.exe`. It prints the path to the new installer.

```text
build\foobar2000\foo_cratesnip.fb2k-component
```

[Install that file](../README.md#install-in-foobar2000) in the intended copy of foobar2000. Apply the change and restart the player so it loads the new DLL. Close any existing editor windows and launch a new one to test the update.

## Check which copy you have

Compare the contents before reinstalling. Run this read-only check from the checkout whose Release EXE you trust. To check a package from another folder, change `$package` to its full path. For portable installs, set `$installed` to the EXE beside the active launcher DLL.

```powershell
$release = '.\build\CrateSnip_artefacts\Release\CrateSnip.exe'
$installed = Join-Path $env:APPDATA 'foobar2000-v2\user-components-x64\foo_cratesnip\CrateSnip.exe'
$package = '.\build\foobar2000\foo_cratesnip.fb2k-component'

$expected = (Get-FileHash -LiteralPath $release -Algorithm SHA256 -ErrorAction Stop).Hash
"Release EXE    $expected"

if (Test-Path -LiteralPath $installed -PathType Leaf) {
    $actual = (Get-FileHash -LiteralPath $installed -Algorithm SHA256).Hash
    "Installed EXE matches Release    $($actual -eq $expected)"
} else {
    "Installed EXE missing at $installed"
}

if (Test-Path -LiteralPath $package -PathType Leaf) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $package).Path)
    try {
        $entry = $zip.GetEntry('CrateSnip.exe')
        if ($null -eq $entry) { throw 'The package contains no CrateSnip.exe' }
        $stream = $entry.Open()
        try {
            $actual = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash
            "Packaged EXE matches Release     $($actual -eq $expected)"
        } finally {
            $stream.Dispose()
        }
    } finally {
        $zip.Dispose()
    }
} else {
    "Package missing at $package"
}
```

`True` means the two executables are byte-for-byte identical. `False` means they differ. Use the commit and build history to establish which copy you intend to distribute. If the installed copy matches and the package differs, rebuild the package before distributing or reinstalling it. This check compares the editor only. Rebuild and reinstall the package for launcher changes even if both checks return `True`.

## Build problems

| Symptom | What to check |
| --- | --- |
| CMake cannot find JUCE | Run `git submodule update --init --recursive`. Check that `libs\JUCE\CMakeLists.txt` exists. |
| CMake reports a different source path, generator or platform | Use the checkout where the cache was created. For a separate test build use a fresh folder such as `-B build-check` and pass the same folder to `cmake --build`. The launcher script and `build.cmd` expect the regular `build\` layout. |
| `CrateSnipTests` is missing | [Enable the test target](testing.md#build-and-run-the-tests) in this build directory. |
| SDK or toolset errors | Verify the SDK root and the Visual Studio C++ workload. The launcher script selects `v143` or `v145` automatically. You can pass `-PlatformToolset v143` or `-PlatformToolset v145` if that toolset is installed. |
| Copying the installed EXE fails | Close all CrateSnip windows, then rerun `.\build.cmd`. |
| The source-size check fails | Read the reported paths and split out a responsibility. See [source-size rules](testing.md#source-size-rules). |
