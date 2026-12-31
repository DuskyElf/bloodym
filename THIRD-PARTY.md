# Third-party software

Bloodym's own code is under the [MIT license](LICENSE). The app also contains the following work by others.

| Part | License | Text |
| --- | --- | --- |
| [Blood](https://github.com/anomalyco/blood) runtime and packages | MIT, with its own notices | `assets/licenses` |
| [FFmpeg](https://ffmpeg.org) 9.1, in the Mac and Linux downloads | LGPL 2.1 or later | `FFmpeg-LGPL.txt` in the app, or in `/usr/share/doc/bloodym` |
| [wgpu-native](https://github.com/gfx-rs/wgpu-native), in the Linux download only | MIT or Apache 2.0 | `linux/wgpu-native-LICENSE.txt` |
| [AppImage runtime 20251108](https://github.com/AppImage/type2-runtime/tree/20251108), in the AppImage only | MIT, with libfuse (LGPL 2.1) and others | `usr/share/doc/bloodym/appimage/` inside the AppImage |
| [yt-dlp/ejs](https://github.com/yt-dlp/ejs), with meriyah and astring | Unlicense, ISC and MIT | `assets/solver` |
| [Geist](https://github.com/vercel/geist-font) font | SIL Open Font License 1.1 | `assets/fonts/Geist-OFL.txt` |
| [Grenze Gotisch](https://github.com/Omnibus-Type/Grenze-Gotisch) font | SIL Open Font License 1.1 | `assets/fonts/GrenzeGotisch-OFL.txt` |
| [Hind](https://github.com/itfoundry/hind) font, for Hindi on Linux | SIL Open Font License 1.1 | `assets/fonts/Hind-OFL.txt` |

## FFmpeg

The Mac app uses unmodified FFmpeg as four separate libraries in `Bloodym.app/Contents/Frameworks`. The Linux package keeps the same four in `/usr/lib/bloodym/lib`, and so does the AppImage, which `--appimage-extract` unpacks. The source code is attached to every release next to the downloads, and `scripts/ffmpeg` is the exact script that builds it. You may replace these libraries with your own build; on a Mac, sign the app again afterwards with `codesign --force --deep --sign - Bloodym.app`.

## AppImage

Run `./Bloodym-*.AppImage --appimage-extract` and open `squashfs-root/usr/share/doc/bloodym/appimage/`. It contains the notices for the runtime, libfuse, squashfuse, musl, mimalloc, zstd and zlib.

Unpack `sources.tar.xz` there for the runtime, libfuse 3.15.0 and squashfuse 0.5.2 source code. The runtime links libfuse statically. Its build applies `patches/libfuse/mount.c.diff` to let the runtime choose the system's mount helper. To rebuild with your own libfuse, see `BUILD.md` and `scripts/common/install-dependencies.sh` in `type2-runtime-20251108/`.
