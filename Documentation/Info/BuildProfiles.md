# Build Profiles

Build Profiles let you save packaging configurations for different platforms and quickly build your game with one click.

## Opening the Packaging Window

Go to **File > Build Profiles** to open the Packaging window.

## Creating a Build Profile

1. Click the **+** button in the Build Profiles list
2. Give your profile a name (e.g., "GameCube Release")
3. Configure the settings:
   - **Platform** - Select your target platform (Windows, Linux, GameCube, Wii, 3DS, etc.)
   - **Embedded Mode** - Embeds assets into the executable (required for console platforms)
   - **Output Directory** - Optional second location. The build always lands in `Packaged/<Platform>/` inside the project; when this is set, the finished build is copied there as well
   - **Use Docker** - Forces Docker-based builds (see Docker section below)

## Building Your Game

1. Select a profile from the list
2. Click **Build** to package your game
3. Click **Build & Run** to package and automatically launch in an emulator, or to run a desktop build made for the computer the editor is on

If the target's toolchain is missing (devkitPro for GameCube, Wii and 3DS, or whatever an addon target checks for), a red line under the Target box says so before you build.

Under the build buttons, **Open Output Folder** opens the packaged folder and a line reports the last build: when it finished, how many files and how large.

## Deployment File Structure

**View Deployment File Structure** answers "which of these files do I copy, and where do they go?" for the selected profile.

It shows the packaged folder as a tree. Every file and folder is marked as one of:

| Mark | Meaning |
|------|---------|
| Copy to the device | Needed at run time. Copy it, keeping the folder structure |
| Inside the executable | Already compiled into the game by this profile's mode. Leave it behind |
| Not needed | Logs, save data from a test run, files a platform does not use |

The top of the window says where things go on the device for the profile's platform, and how many files and megabytes actually need copying. Before the first build it shows the layout the build will produce.

What each packaging mode leaves you to copy:

| Mode | Copy |
|------|------|
| Loose files | The executable, `Engine/`, `<Project>/`, `Config.ini`, `<Project>.octp` |
| Embedded | The executable. On Windows, Linux and Mac also `Engine/Shaders/`, and any raw file (`.png`, `.json`, `.mp4`) not marked Embed |
| Embedded, 3DS | The `.3dsx` only. Everything is in its romfs |
| Static Content | The same files as Loose, stored obfuscated |
| Content Pak | The executable, `Content.pak`, `Config.ini`, and raw files, which stay loose |

Where it goes:

| Platform | Destination |
|----------|-------------|
| Windows, Linux | Any folder. Run the executable from there |
| Mac | The `.app` is the whole game |
| Android | Install the `.apk` |
| GameCube | The SD card root for loose builds. An embedded `.dol` can sit anywhere your loader can start it from |
| Wii | `sd:/apps/<Project>/boot.dol` with `meta.xml` beside it for the Homebrew Channel. Loose content folders go to the root of the SD card or USB drive, not into `apps/` |
| 3DS | `sdmc:/3ds/`. Loose content folders go beside the `.3dsx`. Sound needs `sdmc:/3ds/dspfirm.cdc`, dumped from your own console |

A target provided by an addon lays its package out its own way, so everything it produced is listed as needed.

**Copy Needed Files To...** copies only the entries marked Copy into a folder or SD card you pick, with the same structure. Files with the same name there are replaced; nothing else is touched. For Wii, **Homebrew Channel layout** puts the `.dol` at `apps/<Project>/boot.dol` and writes a starter `meta.xml` if there is none.

## Build & Run Setup

To use Build & Run, you need to configure your emulator paths:

1. Click the gear icon next to "Build & Run"
2. This opens **Preferences > External > Launchers**
3. Set the paths for your emulators:

| Platform | Emulator |
|----------|----------|
| GameCube | Dolphin |
| Wii | Dolphin |
| 3DS | Azahar or Citra |

### Custom Launch Arguments

You can customize how games launch using placeholders:

- `{emulator}` - The emulator executable path
- `{output}` - The built game file path
- `{outputdir}` - The output directory

**Examples:**
- Dolphin fullscreen: `{emulator} -e {output} -f`
- Dolphin with debugger: `{emulator} -e {output} -d`

### 3DS Hardware (3dslink)

To send games directly to your 3DS:

1. Set the **3dslink Path** in Preferences
2. Select **Hardware** under "3DS Launch Method"
3. When you Build & Run, ensure your 3DS has Homebrew Launcher open and ready

### 3DS Targets and Options

Two built-in targets share the 3DS platform:

| Target | Output | Use |
|--------|--------|-----|
| Nintendo 3DS | `Packaged/3DS/<Project>.3dsx` | Homebrew Launcher / 3dslink / Azahar |
| Nintendo 3DS (CIA) | `Packaged/polyphase.n3ds.cia/<Project>.3dsx` + `.cia` | Installable HOME Menu title (FBI, Azahar File > Install CIA) |

Both show a **3DS Target Options** block for the SMDH metadata (Title, Description, Author, 48x48 Icon). The CIA target adds product code, unique id, version, an optional custom RSF, and the HOME Menu banner settings (image or 3D scene, tune, loop). The CIA target needs `makerom` (and optionally `bannertool`, Python + pycgfx for banners). Install them from **Preferences > External > Launchers > 3DS CIA Tools** with the download buttons, or see [3DS Overview](../Development/Platforms/3DS/Overview.md#installable-cia) for manual setup on Windows and Linux.

## Docker Builds
### Requirements

- [Docker Desktop](https://www.docker.com/products/docker-desktop/) installed and running
- The `polyphase-engine` Docker image built (see Docker.md)

### When Docker is Used

| Host OS | Platform | Docker Required |
|---------|----------|-----------------|
| Windows | GameCube, Wii, 3DS | Optional (checkbox). devkitPro builds them natively |
| Windows | Windows | No |
| Linux | Any | Optional (checkbox) |
| Any | Mac | Not available. Mac builds need the Apple toolchain on a Mac |

### Troubleshooting

**"Docker Desktop is not running"**
- Open Docker Desktop and wait for it to start
- Try the build again

**"Docker image not found"**
- Build the Docker image first (see Docker.md)
- Try `wsl docker ...`

## Profile Storage

Build profiles are saved per-project in `{ProjectDir}/Settings/BuildProfiles.json` and travel with your project.

Emulator settings are saved in your user preferences and persist across all projects.
