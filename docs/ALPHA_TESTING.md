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
7. Select with the rectangle (R), ellipse (O), lasso (L) or wand (W). Shift adds,
   Ctrl removes. Then paint, fill, move (V), copy and paste. The Select menu can
   grow, shrink, feather and invert.
8. Resize and turn a layer or a selection with Transform (T). Enter applies,
   Esc goes back.
9. Crop (C), and try Image size, Canvas size and the turns in the Image menu.
10. Draw a gradient (D), clone from another spot (S, Alt+click sets the spot),
   and write text (X). Click a text again to change it.
11. Add an adjustment layer (curves, levels, hue and others) with Adjust. With a
   selection it starts out limited to that area.
12. Add a mask and paint: light colours show the layer, dark ones hide it. The M
   in the layer list switches between painting the layer and its mask. Put layers in a group with Ctrl+G.
13. Save all of that as `.ora` and reopen it.
14. Try a very large image. The limit is 16384 pixels on a side and 134
   megapixels in total.
15. AI > Texture maps, Make seamless and Upscale work without any model. For
   better results open AI > Models and keys and get a model, or add a server
   or service. Select an area, or paint it with the AI mask tool (K), then AI > Fill selected area.
   See [AI_MODELS.md](AI_MODELS.md).

## Canvas types

File > New offers three, and the Image menu changes an open image.

- **Fixed size**: an ordinary image. Zoom runs from 1% to 6400%.
- **Seamless texture**: the edges join up. The image repeats across the window,
  and you can paint or fill over any edge in any repeat. The frame marks one
  tile. Saving as `.ora` remembers this mode; a PNG holds just the one tile.
- **Infinite**: no size and no zoom limit. Scroll in, paint a detail, scroll
  in again. The brush keeps its size on screen. Ctrl+0 shows everything you
  painted, Ctrl+1 returns to 100%, View > Go to start returns to the first
  view. Save as `.iem` to keep it all, or as PNG or JPEG to export what the
  window shows. Paint is pixels, so it looks blocky when you zoom far into it;
  new strokes there are sharp.

## Known limits

- On an infinite canvas you can paint, erase, fill, pick, paste and use plain
  layers. Selections, move and transform, text, gradients, clone, groups, masks
  and adjustment layers need a canvas with a size.
- On an infinite canvas, a fill covers only what is in view.
- "Turn into infinite canvas" starts a new undo history, and an image with
  groups, masks or adjustment layers becomes one layer. Text becomes pixels.
- On a seamless texture, selections, fills, gradients and clone work across the
  edges. Moved, transformed or pasted pixels and text are cut off there.
- No filters such as blur or sharpen yet.
- Text runs left to right, one glyph per character. Arabic, Indic scripts and
  ligatures are not shaped, and a character missing from the font has no
  replacement from another font. If the font of a text is not installed, editing
  it uses another one.
- Turning, stretching or painting on a text needs pixels: the editor turns it
  into pixels or asks you to.
- Clone reads the active layer only.
- Copy and paste work inside the editor, not with other programs.
- While you transform a layer, it is shown on top of the layers above it. The
  applied result is in the right order.
- Selections are not saved in the project file.
- The AI tools need a canvas with a size.
- The connections to OpenAI, Google and Stability AI were tested against a
  stand-in server, not yet with real accounts. Check the first bill.
- AI models on a graphics card are untested. The processor always works.
- The shader workspace is not in the app.
- 8 bits per channel. Colour profiles and photo metadata are dropped on save.
- Saving a large image blocks the window for some seconds.
- Layer names outside Latin scripts show as question marks, but save correctly.
- There is no autosave.
- Colours mix in linear light, so half-transparent paint looks lighter than in
  editors that mix in sRGB.
- Other programs open the `.ora` files, but ignore masks, adjustment layers and
  editable text (the text shows as pixels).
- Unknown blend modes in projects from other programs are shown as Normal.
  Saving then asks for a new file name.
- Two layers cannot be merged when their blend modes would change the picture.

## Report a problem

Say what you did, what you expected and what happened, and include the version
and graphics line from Help > Shortcuts and version, your system, and the file
if you can share it.
