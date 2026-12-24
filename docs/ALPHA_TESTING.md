# Alpha testing guide

Work on copies of your files. This is an early test version.

## Start

- **Windows**: unzip and run `img_edit_modern.exe`. It is not signed yet, so
  Windows may show a SmartScreen warning. Choose "More info", "Run anyway".
- **Linux**: run `./img_edit_modern`. File dialogs use the desktop portal or
  zenity. Without either, the editor asks for a path instead.

- **macOS**: unpack the archive. The app is not signed, so the first time
  right-click it, choose Open and confirm. macOS builds are untested so far.

You can also drop an image on the window or pass a file on the command line.
If the picture area looks wrong, start with `--renderer software`.

## What to try

1. Open a photo (PNG, JPEG, BMP, TGA, GIF), scroll to zoom, hold Space and
   drag to move.
2. Paint with the brush (B), change size with `[` and `]`, erase (E), fill
   (G), pick a colour (Alt+click).
3. Undo and redo a long run of edits (Ctrl+Z, Ctrl+Y).
4. Add layers. Change opacity and blend mode, reorder, rename (double-click),
   merge, hide.
5. Save as `.ora` to keep layers, reopen it, and export a PNG or JPEG.
6. Use a pen tablet if you have one: pressure can drive size and opacity.
7. Try a very large image. The limit is 16384 pixels on a side and 134
   megapixels in total.

## Known limits

- No selections, move, crop, resize, text or filters yet.
- The infinite canvas, AI models and the shader workspace are not in the app.
- 8 bits per channel. Colour profiles and photo metadata are dropped on save.
- Saving a large image blocks the window for some seconds.
- Layer names outside Latin scripts show as question marks, but save correctly.
- There is no autosave.
- Colours mix in linear light, so half-transparent paint looks lighter than in
  editors that mix in sRGB.
- Projects from other programs open with groups flattened and unknown blend
  modes shown as Normal. Saving then asks for a new file name.
- Two layers cannot be merged when their blend modes would change the picture.

## Report a problem

Say what you did, what you expected and what happened, and include the version
and graphics line from Help > Shortcuts and version, your system, and the file
if you can share it.
