# Third-party software

Bloodym's own code is under the [MIT license](LICENSE). The app also contains the following work by others.

| Part | License | Text |
| --- | --- | --- |
| [Blood](https://github.com/anomalyco/blood) runtime and packages | MIT, with its own notices | `assets/licenses` |
| [FFmpeg](https://ffmpeg.org) 9.1, in the Mac download only | LGPL 2.1 or later | `FFmpeg-LGPL.txt` in the app |
| [yt-dlp/ejs](https://github.com/yt-dlp/ejs), with meriyah and astring | Unlicense, ISC and MIT | `assets/solver` |
| [Geist](https://github.com/vercel/geist-font) font | SIL Open Font License 1.1 | `assets/fonts/Geist-OFL.txt` |
| [Grenze Gotisch](https://github.com/Omnibus-Type/Grenze-Gotisch) font | SIL Open Font License 1.1 | `assets/fonts/GrenzeGotisch-OFL.txt` |

## FFmpeg

The Mac app uses unmodified FFmpeg as four separate libraries in `Bloodym.app/Contents/Frameworks`. Its source code is attached to every release next to `Bloodym.dmg`, and `scripts/ffmpeg-macos` is the exact script that builds it. You may replace these libraries with your own build; sign the app again afterwards with `codesign --force --deep --sign - Bloodym.app`.
