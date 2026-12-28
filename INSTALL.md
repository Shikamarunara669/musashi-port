# How to install

You need **your own copy of the game**. Nothing of it is in the downloads: the launcher builds the game on your computer from your disc.

| | |
| --- | --- |
| **The game** | *Musashi: Samurai Legend*, **USA** version (SLUS-20983), as an `.iso` made from your own disc ([how](#your-disc-image)) |
| **Computer** | Windows 10/11 (64 bit), Linux (64 bit, 2024 or newer) or a Mac with Apple Silicon (M1 or newer, macOS 13) |
| **Graphics card** | Vulkan, with a current driver |
| **Memory, space** | 4 GB of memory, 8 GB free while it builds, about 2.5 GB afterwards |

Two ways lead to the game:
- **[The launcher](#with-the-launcher)**: for everyone. Download, drop your disc image on it, wait once, play.
- **[From the source](#from-the-source)**: for people who want to change the code.

**What has been tested:** on Windows the launcher built the game from the disc image and played it, on Linux it built the game. The Mac launcher
has not been started on a Mac yet, and the Android app not on a phone. If something stops, please
[open an issue](https://github.com/Shikamarunara669/musashi-port/issues) with the end of the log ([where it is](#problems)).

## With the launcher

Get it from the [releases](https://github.com/Shikamarunara669/musashi-port/releases) and unpack the **whole** folder.

| System | Start it |
| --- | --- |
| **Windows** | Unpack to a short path outside *Program Files*, for example `C:\Games\Musashi`. Double-click `Musashi.exe`. If Windows warns about an unknown program: *More info*, *Run anyway*. |
| **Linux** | Unpack to your home folder. Start `Musashi` (double-click, or `./Musashi` in a terminal). |
| **Mac** | Move `Musashi.app` to *Applications* and open it. The first time macOS blocks it, because no registered developer signed it: *System Settings*, *Privacy & Security*, *Open Anyway*. |

1. Drop your `.iso` on the window, or press *Find it for me*. Then press **Install**.
2. Wait. The launcher checks the disc, turns it into code and builds the game: about 10 minutes on a fast computer, up to an hour or more on a
   slow one. You can close it and go on later: it continues where it stopped.
3. **Continue**, **Play**. This was only needed once.

`VCRUNTIME140.dll` or `MSVCP140.dll` is missing on Windows? Install [Microsoft's Visual C++ runtime](https://aka.ms/vs/17/release/vc_redist.x64.exe).

**Updating:** unpack the new version over the old folder and start it. It uses the disc image that is already there and builds the game anew once.

Go on with [Using it](#first-start).

### HD textures
They are not part of the download, because packs are made from the game's art. If you have a pack on your computer: press **HD textures** in the
launcher and choose the `.zip`, or drop it on the window. By hand, put its files into the folder `textures` ([where](#where-things-are)) and start again.

## Your disc image

Put your PS2 disc into a computer with a DVD drive and make an image of it: on Windows with
[ImgBurn](https://www.imgburn.com) ("Create image file from disc"), on Linux with
`dd if=/dev/sr0 of=Musashi.iso bs=2048 status=progress`. The file has to be an `.iso`. The script checks the disc before it does anything.

## From the source

A script does the work: you install a few free tools, give it your disc image and wait, from half an hour to about two hours.
The Linux script was run from start to finish on Ubuntu 24.04. The Windows and Mac scripts use the same steps but have not been run as a whole yet.
Windows needs about 10 GB more for Microsoft's build tools.

### Windows

**1. Install the tools.** Right-click the Start button, choose *Terminal* and paste these three lines one after the other. Say
yes when Windows asks. The last one is several GB.

```bat
winget install --id Git.Git -e
winget install --id Python.Python.3.12 -e
winget install --id Microsoft.VisualStudio.2022.BuildTools -e --override "--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --add Microsoft.VisualStudio.Component.VC.Llvm.Clang --add Microsoft.VisualStudio.Component.VC.CMake.Project"
```

**2. Get the source.** Close the terminal, open a new one and paste:

```bat
git clone https://github.com/Shikamarunara669/musashi-port C:\musashi-port
```

Keep the folder's path short and without spaces, like the one above.

**3. Build.** Open `C:\musashi-port` in File Explorer and drop your `.iso` on **`install.bat`**. Leave the window open until it
says *Done*. Step 4 of 5 is the long one and shows nothing while it works.

**4. Play.** The game is `C:\musashi-port\out\Musashi\Musashi.exe`. Move the whole `Musashi` folder wherever you like, but not into
*Program Files*. Go on with [Using it](#first-start).

If Windows says that `VCRUNTIME140.dll` or `MSVCP140.dll` is missing on another PC, install
[Microsoft's Visual C++ runtime](https://aka.ms/vs/17/release/vc_redist.x64.exe) there.

### Linux and Steam Deck

**1. Install the tools.** Ubuntu 24.04, Debian 13, Mint 22 and newer:

```sh
sudo apt install git python3 clang cmake ninja-build pkg-config \
  libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libgl-dev \
  libavcodec-dev libavformat-dev libavutil-dev libswresample-dev libswscale-dev
```

Other systems have the same packages under similar names. Clang has to be version 17 or newer.

**2. Get the source and build.** The folder's path must not contain spaces.

```sh
git clone https://github.com/Shikamarunara669/musashi-port ~/musashi-port
cd ~/musashi-port
./install.sh "/path/to/Musashi.iso"
```

**3. Play.** The game is `~/musashi-port/out/Musashi/Musashi`. Go on with [Using it](#first-start).

**Steam Deck:** build on a PC with Linux, since SteamOS locks its system folders. Copy the `Musashi` folder over, then add `Musashi` to
Steam in desktop mode as a non-Steam game. The program uses the FFmpeg libraries of the system it was built on. If it does not start
on the Deck, that is the likely reason. This has not been tried yet.

### Mac

**1. Install the tools.** Install [Homebrew](https://brew.sh), then paste into Terminal:

```sh
xcode-select --install
brew install git python cmake ninja pkgconf ffmpeg molten-vk
```

**2. Get the source and build:**

```sh
git clone https://github.com/Shikamarunara669/musashi-port ~/musashi-port
cd ~/musashi-port
./install.sh "/path/to/Musashi.iso"
```

**3. Play.** The game is `~/musashi-port/out/Musashi/Musashi.app`. Keep Homebrew's `ffmpeg` installed: the app uses it. Go on with
[Using it](#first-start).

## Android

The launcher on your computer makes the Android app for you, from your own disc. A phone cannot do that by itself.

1. Install the game on your computer with the launcher, as above.
2. In the launcher, open the last page, **Android**, and press **Make the Android app**. It takes about as long as the first
   installation. You can stop it: it goes on from there the next time.
3. Press **Open the folder**. The folder `Musashi for Android` has all the phone needs: the app, your disc image and the
   HD textures if you installed them.
4. Connect the phone with a USB cable, choose **File transfer** on it, and copy the whole folder into its folder `Download`.
5. On the phone, open **Files > Download > Musashi for Android** and tap `Musashi.apk`. Allow the installation when Android
   asks. If Play Protect warns: **Install anyway**. The app does not come from the store.
6. Open Musashi, tap **Find it for me** and allow access to the files. Then tap **Install**.
7. HD textures: press **HD textures** in the app. It finds them in the same folder.
8. When the game runs, delete the folder in `Download`.

You need Android 10 or newer, a 64 bit phone or tablet with Vulkan 1.1, and 5 GB free while installing (8 GB with HD textures).
Slow? On the page Video: Internal resolution at its lowest, Upscaling FSR 3, Frame generation "30 to 60".

A newer launcher: open the page and press **Make it again**, then install the new app over the old one. Your saves stay.
Keep the file `game/android.key`: Android accepts a newer app only if it was made with the same key.

From the source, without the launcher: [android/README.md](android/README.md).

## Using it

1. A game built from the source asks for your disc image once more at the first start: drop the `.iso` on the window.
2. The launcher opens. **Play** starts the game. *Video*, *Controls*, *Cheats*, *Mods* and *Languages* are along the top.
3. In the game, **Select** on the controller opens the settings.

Any usual controller works.

**Slow computer?** On the page *Video* set *Internal resolution* to the lowest, *Upscaling* to *FSR 3* and *Frame generation* to *30 to 60 fps*.

### More languages
Page *Languages*: give it an image of your own European disc (SLES-53521) for French, German, Spanish and Italian texts.

### Where things are
Beside the program (Windows, Linux), in `~/Library/Application Support/Musashi` (Mac), in `Android/data/com.ps2x.runner/files` (Android):

| | |
| --- | --- |
| `disc/mc0` | Your saves. Copy this folder to keep them safe or to take them to another computer. |
| `textures` | HD textures: `new.pak` and `new.pak.more` |
| `game` | The game built by the launcher. Delete it and the launcher builds it anew. |
| `ps2x_settings.ini` | Settings |

## Updating

**Launcher:** unpack the new one over the old one. Saves and settings stay. If the game has to be built anew, the setup opens with your disc image already chosen: press *Install*.

**Source:**

```sh
git pull
```

Then run the script again with your `.iso`. Only what changed is built, so it is much quicker. To make the code from the disc anew,
delete `out/.disc_done` (Windows: `out\disc_done.txt`) first. Copy the new program over the old one: your saves and settings stay.

## Problems

| What you see | What to do |
| --- | --- |
| *... is not on this disc* | The image is not the USA version (SLUS-20983). |
| *... is damaged or changed (CRC ...)* | Make the image again from the disc. Patched images do not work. |
| *This is not a disc image* | The file is a `.bin`, `.chd` or `.cso`. Make or convert it to a plain `.iso`. |
| *The game could not be built* | Press *Install* again: it goes on where it stopped. Virus scanners can slow it down or stop it: exclude the folder. |
| *The folder "tools" is not complete* | Unpack the whole download, not only the program. |
| *Something is missing: ...* | Do step 1 for your system again, then open a new terminal. |
| *... exists but is not complete* | A download was cut off. Delete `ps2xRuntime/third_party/parallel-gs` and start the script again. |
| *The build ended with an error* | Look at the end of `out/install.log`. *Killed* or *out of memory*: close other programs, 8 GB of memory are the least. |
| The game does not start, or the window stays black | Update the graphics driver. The log says what happened: `logs` beside the program on Windows, `musashi.log` elsewhere. |
| The disk is full afterwards | Launcher: the folder `tools` is only needed for building. Source: `out/game` and `out/recomp` can be deleted, keep `out/Musashi`. |

## Please do not share your build

The finished program contains code made from the game. It is for you alone: do not upload it, and do not add it to an issue. The same goes for
your disc image, for the launcher's folder `game` and for the folders `ps2xRuntime/src/runner` and `ps2xRuntime/src/dlls`.

Not affiliated with Sony or Square Enix.
