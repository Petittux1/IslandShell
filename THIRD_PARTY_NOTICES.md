# Third-Party Notices

IslandShell is licensed under the GNU General Public License v3.0 (see `LICENSE`).

The optional bundled macOS-style icon pack in `assets/icons/macos/` is assembled from the following open-source projects using `tools/build_macos_icon_pack.py`:

## WhiteSur Icon Theme
- **Repository**: https://github.com/vinceliuice/WhiteSur-icon-theme
- **Author**: vinceliuice
- **License**: GNU General Public License v3.0 (GPL-3.0)
- **Usage**: Selected `places`, `devices`, `mimetypes`, and `apps` icons rasterized to 256×256 RGBA PNG for the optional macOS icon pack.

## mac-icons
- **Repository**: https://github.com/sameerasw/mac-icons
- **Author**: Sameera Wijerathna (`sameerasw`)
- **License**: Open-source / CC0 (per author's repository terms)
- **Usage**: Selected modern macOS folder icons (`folder`, `desktop`, `downloads`, `documents`, `pictures`, `music`) normalized to 256×256 RGBA PNG.

## Custom User Overrides
Users may optionally drop their own `.png` or `.ico` icons (for example, downloaded from https://macosicons.com/) into `%APPDATA%\MacIslandDock\icons\` (`places\`, `mimetypes\`, `apps\`, or flat in `icons\`). IslandShell does **not** redistribute icons from macosicons.com.
