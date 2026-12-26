# Alpha testing guide

Work on copies of your files. This is an early test version.

## Start

- **Windows**: unzip and run `WhiteRoom.exe`. It is not signed yet, so
  Windows may show a SmartScreen warning. Choose "More info", "Run anyway".
- **Linux**: run `./whiteroom`. File dialogs use the desktop portal or
  zenity. Without either, the editor asks for a path instead.

- **macOS** 11 or newer, Apple silicon and Intel: unpack the archive and move the
  app where you like. It is not signed with an Apple developer account, so macOS
  refuses it at first. Then open System Settings, Privacy & Security, scroll down
  and choose Open Anyway. Up to macOS 14, right-click and Open does the same.

You can also drop images on the window or pass files on the command line.
If the picture area looks wrong, pick another entry under View > Graphics and
restart, or start once with `--renderer software`.

Help > Shortcuts and version shows how long the last start took. Point at the
time to see each step. To write it to a file instead, start with
`--startup-time times.txt`. The program then closes by itself.
On Windows the first pictures are drawn without the graphics card, because its
driver takes longer to load than the rest of the program. The last lines of the
list show when the graphics card took over.

## Autosave and recovery

While you have unsaved changes, White Room keeps a recovery copy of them, by
default every 2 minutes. It is made in the background, and your own files are not
touched. After a crash or a power cut, the next start offers what was left. You
can open or delete each copy, open them all, or leave it for later under File > Recover unsaved
work. A recovered picture has its layers, but not its undo history. Copies are
deleted when you save or choose "Don't save", and unopened ones after 30 days.

Edit > Settings (Ctrl+,) changes how often copies are made, where they are kept
and for how long, or turns them off. It can also save to the file itself at the
same times, for pictures whose file type keeps everything. That replaces your
file without asking, so it is off at first. If another program changes the file
in the meantime, White Room leaves it alone and keeps a recovery copy instead.

## What to try

1. Open a photo (PNG, JPEG, WebP, TIFF, PSD, EXR, HDR, GIF, BMP, TGA, SVG or a raw photo),
   scroll to zoom, hold Space and drag to move. What each type can hold is in
   [FILE_FORMATS.md](FILE_FORMATS.md).
   Choose several files at once, or drop them on the window: each gets a tab.
   Ctrl+Tab goes to the next one. Ctrl+W or the cross on its tab closes one,
   also the last, which leaves an empty image. A dot marks unsaved changes. An
   empty image that you never touched makes way for the first file.
2. Paint with the brush (B), change size with `[` and `]`, erase (E), fill
   (G), pick a colour (Alt+click). Choose colours on the wheel: the ring sets the
   hue, the triangle how pure, light or dark it is.
3. Undo and redo a long run of edits (Ctrl+Z, Ctrl+Y).
4. Add layers. Change opacity and blend mode, reorder, rename (double-click),
   merge, hide.
5. Save as `.ora` to keep layers, reopen it, and export a PNG or JPEG. Try a
   `.psd` as well, in both directions if you have another program that reads it.
6. Use a pen tablet if you have one: pressure can drive size and opacity.
7. Select with the rectangle (R), ellipse (O), lasso (L) or wand (W). Shift adds,
   Ctrl removes. Then paint, fill, move (V), copy and paste. The Select menu can
   grow, shrink, feather and invert. Copy in White Room and paste into another
   program, and the other way round. Image files copied in the file manager
   paste as layers too. Edit > Settings can keep the clipboard to White Room.
   Edit > Paste as new image (Ctrl+Shift+V) makes an image of its own instead,
   as large as what was copied. Copied files open as if you had chosen them.
   To line things up: show rulers (Ctrl+R), drag a guide out of one and, with
   Move, drag it back to remove it. Ctrl+' shows a grid. Layers, selections,
   the crop box and shapes snap to guides, the grid, the canvas and other
   layers; hold Ctrl during a drag to place freely. View > Guides, grid and
   snapping sets the rest. Several layers: Ctrl or Shift+click them in the list,
   or Ctrl+click and Ctrl+Shift+click with Move. They move, transform, hide,
   duplicate, delete and group (Ctrl+G) together.
8. Resize and turn a layer or a selection with Transform (T). Then try Skew,
   Distort, Perspective and Warp in the tool's options; in Free, Ctrl+drag a
   corner to distort it or a side to skew it. Enter applies, Esc goes back.
   Then try AI select (A): get its model from the tool's options,
   click an object, or drag a box around it. Shift+click adds a part to it and
   Ctrl+click leaves a part out.
9. Crop (C), and try Image size, Canvas size and the turns in the Image menu.
10. Draw a gradient (D) and write text (X). Click a text again to change it. The font list shows each
   name in its own font. Point at one to see all its characters, and turn the
   mouse wheel with Shift held for the next page.
    - Drag instead of clicking to write in a box that wraps the words. Drag its
      corner to resize it. Align can justify the lines of a box.
    - Select part of the text in the field to give it its own font, size,
      colour, bold, italic, underline, strike out, letter spacing or height
      above the line. Bold and italic are made from the font at hand; for a
      font's own, choose that font.
    - Click near the outline of a shape or pen path to write along it, or pick
      the path under Path. Start moves the text along it.
    - Text stays text when turned, skewed or mirrored. Text on a path also
      follows moves, even scaling and turning.
    - Type straight onto the image: click in the text to place the caret, drag
      or double-click to select, and use the arrow, Home and End keys.
    - Not yet: vertical text, and
      scripts that join or reorder letters. A path is copied into the text, so
      changing the shape later does not move the text.
11. Add an adjustment layer with Adjust: curves, levels, exposure, colour
   balance, vibrance, white balance, photo filter, black and white, channel
   mixer, selective colour, gradient map and others. With a selection it starts
   out limited to that area. Its settings and a histogram appear at the top of
   the side panel (View > Histogram shows the histogram at any time).
   Try the blend modes; point at one in the list to read what it does. Clip a
   layer to the one below with Clip (Ctrl+Alt+G): it then shows only where that
   layer has pixels. Several layers, adjustments and groups can be clipped to one.
12. Add a mask and paint: light colours show the layer, dark ones hide it. The M
   in the layer list switches between painting the layer and its mask. Put layers in a group with Ctrl+G.
13. Save all of that as `.ora` and reopen it. Do it once with 16 and once
   with 32 bits per channel as well (File > New, or Image > Colour depth).
14. Try a very large image. The limit is 16384 pixels on a side and 134
   megapixels in total.
15. AI > Texture maps, Make seamless and Upscale work without any model. For
   better results open AI > Models and keys and get a model, or add a server
   or service. Select an area, or paint it with the AI mask tool (K), then AI > Fill selected area.
   AI > Upscale lists its models with a Get button each; the first one also
   installs the library they need. See [AI_MODELS.md](AI_MODELS.md).
    AI > Repair photo takes a grainy, blocky or motion-blurred photo and adds a
    repaired layer. AI > Colourise does the same for the colours of a black and
    white photo. Get a model first under AI > Models and keys.
    On a material, such as File > Example materials, press Upscale textures on
    the Channels tab (or use AI > Upscale). Every texture is made larger and the
    result opens as a new image with the same model and shader. The model does
    the colour and emissive textures. The other maps are resized smoothly unless
    you tick "Use the model on the other maps too".
16. File > New: choose A4, A5, Letter or another paper under Size, and a
   resolution. 300 DPI is usual for print. Any other number can be typed in at
   the end of the list. Image > Image size changes the resolution later.
17. File > Print (Ctrl+P). An image made for a paper size starts at its actual
   size, others are fitted to the page. The preview shows where the picture
   lands. On Windows the system's print dialog follows, where you choose the
   printer and the copies. On an infinite canvas the current view is printed.
18. On Windows the editor draws its own title bar. Drag the free space beside the
   menus to move the window or snap it to a side, double-click it to maximize,
   right-click it for the window menu, and pull the edges to resize. On Windows
   11, pointing at the maximize button should offer the snap layouts.
19. Try the Filters menu: blur, sharpen, noise, distort and pixelate. The picture
   shows the result while you move the settings. For filters with a centre, click
   the picture to place it. Enter applies, Esc goes back, Ctrl+F repeats the last
   filter. With a selection only that area changes.
20. Retouch a photo. Heal (J): paint over a spot, a wire or a scratch, a little
   wider than it is. The red marks turn into texture from nearby when you let go.
   If it picks the wrong place, undo and Alt+click a better one; Source goes back
   to automatic. Smudge (M) drags the picture along. Dodge (Y) lightens and burn
   (N) darkens; choose shadows, midtones or highlights. Clone (S) copies from
   the place you Alt+click, without fitting it in.
21. File > Save as / Export: choose PDF. Open the file in a PDF reader and check
   the page size, the colours and any transparent areas.

## Brushes

With the brush or the eraser chosen, the panel has a list of presets (round, ink
pen, pencil, calligraphy, chalk, charcoal, bristles, spray and more) and a
sample stroke.

- Shape: the tip, spacing, roundness, angle, and whether the tip turns with the
  stroke. Texture: a grain that stays put on the canvas. Scatter and variation:
  chance changes from dab to dab.
- Smoothing steadies a shaky line. The paint trails the pointer and catches up
  when you let go.
- Tip > From a picture makes a tip from an image: its transparency, or else its
  dark parts, paint. Grain > From a picture does the same for a texture, where
  light parts paint.
- Save brush keeps the current settings under a name of your own.
- Smudge, heal, clone, dodge, burn and painting on a 3D model stay round.

## Shapes and the pen

- Shape (U) drags out rectangles (with round corners), ellipses, polygons, stars
  and lines. Each is a layer of its own that stays a shape.
- Pen (P): click for corners, drag for curves, click the first point to close the
  path, Enter to leave it open. On a shape layer, drag points and handles, click
  the path to add a point, Delete removes one, and Ctrl+click (Cmd on a Mac)
  turns a corner into a curve and back.
- Fill, outline colour and width, dashes, ends and corners can be changed later.
- Move and Transform keep shapes sharp. Distort, Perspective, Warp and moving
  only selected pixels turn them into pixels, as does painting after Layer > Turn
  shape into pixels.
- Projects (.ora) keep shapes, and so does a PSD opened here again. Other
  programs and other formats get pixels.
- Not on an infinite canvas. On a seamless texture a shape is cut off at the edges.

## Editable filters

A filter from the Filters menu now stays on the layer. It is listed under the
layer: click its name to change the settings, tick it to show or hide it, use the
arrows to change the order, or press x to remove it. Right click to apply the
filters for good. Painting goes on underneath them.

- Untick "Keep editable" in the filter's window to change the pixels for good, as
  before. With a selection, on a mask or on an infinite canvas that is always so.
- A layer can keep up to 8 filters.
- Spin, zoom and the distortions, and any filter too slow to follow the brush,
  step aside while you paint and return when you lift the pen.
- Projects (.ora) keep them. Other programs that open the project see the layer
  without them. PSD files get the filtered pixels.

## Layer effects

Layer > Layer effects, or the Effects button under the layer buttons, gives a
pixel, text or shape layer a drop shadow, outer glow, inner shadow, inner glow, colour
overlay, bevel and emboss, or stroke. They follow the layer as you paint, erase,
mask or move it, and can be changed at any time.

- Projects (.ora) keep them. Other programs that open the project see the layer
  without them. PSD files keep them, for Photoshop too. Exported pictures show them.
- Not on groups or on an infinite canvas.
- While the Move tool drags selected pixels, the dragged part shows without them.

## PSD files

Text, layer effects, adjustments and smart objects are now kept. What helps most
is trying files from Photoshop or another editor, and opening ones saved here in
it: does text stay text, do effects and adjustments look right, does it complain?
None of this has been tried in Photoshop yet. A message lists what could not be
kept when you open or save a file.

## Actions and batches

Edit > Actions records edits and makes them again on another picture. Choose
Record a new action, edit, then Stop and save. Undo while recording takes a
step out. Play on this picture runs it, and one undo takes it all back.

File > Batch process runs an action over many files, or only converts or
shrinks them. Add files or a folder, choose the action, and press Start. The
results go to a folder "White Room batch" next to the originals, and an
existing file is never replaced unless you tick Overwrite the original files.

Things to try:

- Record a filter, an adjustment layer and Image size, and run them over photos
  of different shapes and sizes.
- Run the same batch twice: the second results get " (2)".
- Keep painting while a large batch runs.

Brush strokes, text, shapes, pasting, imports and AI results are not recorded.
The Actions window says so, and leaves them out of the saved action.

## Materials and shaders

Press F6, or choose View > Material and shader workspace.

The quickest start is **File > Example materials**, or the Examples button in the
workspace. Each one opens as a new document with a layer for each texture:

| Example | Shows | Try |
| --- | --- | --- |
| Brick wall | A normal map beside the bare model | Move "Without the map up to", then tick "Green points down" |
| Rainy cobblestones | The height channel holds puddles | Paint the height layer darker |
| Snowy rock | A cover that follows the normals | Make the colour green for moss |
| Painted metal | Roughness and metallic for paint, rust and steel | Paint black on the metallic layer |
| Sci-fi panel | Pulses in the emissive channel | Paint your own lights on the emissive layer |
| Lava | Animated glow | Move Heat and Speed |
| Leather | Two normal maps in one shader | Zoom in and move "Detail strength" |
| Woven cloth | Sheen instead of a highlight | Change the sheen colour |
| Stream | Ripples that follow a flow map | Paint blue on `[texture1]` for foam |
| Raised tiles | Parallax depth on a flat square | Turn the view, move Depth |

Under the materials are three submenus of example shaders, which work out their
whole picture themselves. **Space shaders** has Black hole, Starfield, Nebula,
Spiral galaxy, Comet, Hyperspace, Star, Gas giant, Living planet and Cratered
moon. **Nature and effects shaders** has Aurora, Ocean sunset, Fireworks,
Lightning storm, Campfire, Snowfall, Rainy window, Underwater, Plasma orb and
Hologram. The flat scenes are image shaders, so "Apply to active layer" keeps a
frame as a picture. Turn off "Own night sky" in Snowfall, or "Own city lights" in
Rainy window, to use them on your own picture.

**Weapon effect shaders** has Laser beam, Lightning gun, Plasma bolt, Rail gun,
Energy blade, Muzzle flash, Explosion, Shockwave, Flamethrower, Ice blast, Homing
missiles and Energy shield. Tick "Transparent background" before applying one of
the flat effects to get a layer you can lay over another picture.

1. Open a texture. It shows on a ball. In the Model tab load a `.glb`, `.gltf`,
   `.fbx` or `.obj` file, or drop one on the window. Drag to turn it, scroll to
   zoom, middle button to move, Shift and drag to move the light.
2. In Channels press Add next to Normal, Roughness and so on. A layer belongs to
   a channel through the tag in its name, and a tag on a group counts for all of
   it. The image shows the channel of the active layer.
3. Tick "Paint on model" and paint across the seams. With "Paint along" one
   stroke also paints other channels, such as height.
4. Make a normal map from height, or with AI > Texture maps.
5. In Bake make ambient occlusion or curvature, or normals from a detailed model.
6. In Shader pick one from the Shaders list, move its settings and change its code. It compiles
   while you type. Open a `.hlsl` file to edit it in another program: the view
   follows each time you save it.
7. The image examples work on the active layer instead of a model. "Apply to
   active layer" adds the result as a new layer.
8. In Export choose Unity, Unreal Engine or Godot. Check the normal map in your engine.
9. Save as `.ora` and reopen it: the model, the shader and its settings come back.
10. The shader text is coloured and numbered, and the line of an error turns red.
    Rest the mouse on a colour written as numbers, such as `float3(1, 0.5, 0)`,
    or on the name of a colour setting, to see it. "Colours" above the text
    lists them all; pick one to go to its line. "Edit highlighting..." opens a
    INI file of your own with the colours and word lists (not on phones).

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
  new strokes there are sharp. The selection and editing tools, text, groups,
  masks and adjustment layers work at any zoom.

## Known limits

- Infinite canvases have no rulers, guides, grid or snapping.
- With several layers picked, whole layers move even with a selection, and
  painting, opacity, blend mode and effects apply to the active layer only.
- Crop, Image size, Canvas size, Crop to selection and turning the whole image
  are off on an infinite canvas, because it has no size and no edges. Turn or
  flip single layers instead, and use a selection or a mask to cut things out.
- AI select does not work on an infinite canvas yet.
- On an infinite canvas, a fill, the wand and a gradient without a selection
  work on what is in view. Copy and paste takes the pixels as you see them at
  the current zoom; Move and Copy to new layer keep the finer detail.
- Very large areas can be too much to transform, grow or feather when you are
  zoomed far in. The editor says so; zoom out and try again.
- An `.iem` file with groups, masks, adjustment layers or text does not open in
  version 0.5.1 or older.
- An `.iem` file with clipped layers, or blended as sRGB values, does not open in
  version 0.16.1 or older. Those versions open such `.ora` files, but show them
  without clipping and with unknown blend modes as Normal.
- An `.iem` file with 32 bits or a colour profile does not open in version 0.16.1 or
  older. Those versions open such `.ora` files with 8 bits, and as sRGB.
- "Turn into infinite canvas" starts a new undo history.
- On a seamless texture, selections, fills, gradients and clone work across the
  edges. Moved, transformed or pasted pixels and text are cut off there.
- A filter changes the pixels of one layer. It does not stay editable
  afterwards, but it can be undone.
- On an infinite canvas a filter works on the selection, or without one on what
  is in view, as you see it at the current zoom.
- On a seamless texture, spin blur, zoom blur and the polar filter do not join up at
  the edges.
- Large spin and zoom blurs, wide smoothing and noise reduction take some
  seconds on a big photo. The part in view is worked out first.
- Text runs left to right, one glyph per character. Arabic, Indic scripts and
  ligatures are not shaped, and a character missing from the font has no
  replacement from another font. If the font of a text is not installed, editing
  it uses another one.
- Going to another tab stops a bake in the material workspace, and turns the
  model back to where it started.
- On an infinite canvas there is Skew but no Distort, Perspective or Warp yet.
- A warp has one grid of 4 x 4 points and no ready-made shapes.
- Turning, stretching or painting on a text needs pixels: the editor turns it
  into pixels or asks you to.
- Clone and heal read the active layer only.
- Heal copies from one place for each piece of a stroke. Where lines or patterns
  must meet, choose the place yourself. Very large strokes take some seconds.
- On an infinite canvas heal and smudge work on the picture as you see it: finer
  detail under the brush becomes as coarse as the view.
- On Linux and macOS, what you copied can be pasted elsewhere only while White
  Room is open. On Windows it stays after you quit. On Linux with X11, a
  picture that takes more than about 16 MB as a PNG does not reach other programs.
- Programs that cannot paste PNG get the picture on white, without transparency.
  Other programs always get 8 bits per channel.
- While you transform a layer, it is shown on top of the layers above it. The
  applied result is in the right order. Layers clipped to it are hidden meanwhile.
- Selections are not saved in the project file.
- The AI tools need a canvas with a size.
- The connections to OpenAI, Google and Stability AI were tested against a
  stand-in server, not yet with real accounts. Check the first bill.
- AI models on a graphics card are untested. The processor always works.
- The 3D view needs Direct3D 12, Vulkan or Metal. Vulkan was tested with a
  software driver, not yet on a real graphics card.
- On a Mac, the window was tested with Metal on an Intel machine. The 3D view's
  shaders pass Apple's compiler, but nobody has seen the 3D view on a Mac yet.
- The material workspace needs a canvas with a size.
- Models: no animation and no automatic unwrapping, so painting needs a model
  with texture coordinates. Textures inside a model file are not imported.
- The 3D view shows textures at up to 4096 pixels a side. Exports are full size.
- Turning or mirroring a normal map layer moves its pixels, but does not turn
  the directions stored in them.
- Texture export writes PNG with the depth of the image, or uncompressed KTX2 with
  8 bits. A 32-bit image exports 16 bits. No EXR.
- A shader that takes very long can make the graphics driver stop. The editor
  then offers to start the 3D view again.
- A0 at 300 DPI is larger than an image can be. Use 200 DPI, or a smaller paper.
- Most printers leave a few millimetres blank at the edges, so an image that
  fills the paper loses its rim at actual size. Fit to page keeps all of it.
- One image prints on one page: no posters over several sheets.
- PDF export writes one flat page, and PDF files cannot be opened.
- On Linux and macOS printing uses CUPS. The preview does not know the blank
  edges of the printer.
- In 16-bit and 32-bit images, layer masks, selections, brush colours, the picture on the screen, AI results, shader results and textures baked
  from a model still have 8 bits.
- The screen shows nothing brighter than white, also on an HDR screen, and brushes
  cannot paint brighter than white.
- Images are always edited in RGB. CMYK, Lab and grey files are converted when they
  open, and Export for print converts them back. There are no CMYK plates to paint on.
- On phones there is no Export for print, and no profile from a file.
- Photo metadata is dropped on save.
- Saving a large image blocks the window for some seconds.
- Layer names outside Latin scripts show as question marks, but save correctly.
- Layers of new images are blended as sRGB values, as in most editors. Projects
  from version 0.16.1 or older keep linear light, where see-through layers look
  lighter. Image > Blend layers in switches between the two. Brush strokes within
  one layer always mix in linear light.
- Other programs open the `.ora` files, but ignore masks, clipping, adjustment
  layers, editable text and shapes (both show as pixels).
- Unknown blend modes in projects from other programs are shown as Normal.
  Saving then asks for a new file name.
- Two layers cannot be merged when their blend modes would change the picture.

## Report a problem

Say what you did, what you expected and what happened, and include the version
and graphics line from Help > Shortcuts and version, your system, and the file
if you can share it.
